#include "selfsynth/log/session_log.hpp"

#include "selfsynth/music/serialization.hpp"

#include <sqlite3.h>

#include <chrono>
#include <string>
#include <utility>
#include <vector>

namespace selfsynth::log {
namespace {

struct DatabaseCloser {
    void operator()(sqlite3 *database) const noexcept {
        if (database != nullptr) {
            sqlite3_close(database);
        }
    }
};

struct StatementFinaliser {
    void operator()(sqlite3_stmt *statement) const noexcept {
        if (statement != nullptr) {
            sqlite3_finalize(statement);
        }
    }
};

using Database = std::unique_ptr<sqlite3, DatabaseCloser>;
using Statement = std::unique_ptr<sqlite3_stmt, StatementFinaliser>;

constexpr const char *schema_sql = R"sql(
PRAGMA foreign_keys = ON;
CREATE TABLE IF NOT EXISTS sessions(
  id TEXT PRIMARY KEY NOT NULL,
  seed INTEGER NOT NULL,
  key TEXT NOT NULL,
  preset_json TEXT NOT NULL,
  taste_json TEXT NOT NULL,
  created_at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS progressions(
  session_id TEXT NOT NULL REFERENCES sessions(id) ON DELETE CASCADE,
  ordinal INTEGER NOT NULL,
  seed INTEGER NOT NULL,
  kept INTEGER NOT NULL,
  pinned INTEGER NOT NULL,
  data TEXT NOT NULL,
  PRIMARY KEY(session_id, ordinal)
);
CREATE TABLE IF NOT EXISTS feedback(
  session_id TEXT NOT NULL REFERENCES sessions(id) ON DELETE CASCADE,
  ordinal INTEGER NOT NULL,
  bar INTEGER NOT NULL,
  button TEXT NOT NULL,
  PRIMARY KEY(session_id, ordinal)
);
)sql";

[[nodiscard]] auto prepare(sqlite3 *database, const char *sql, std::string &error) -> Statement {
    sqlite3_stmt *raw = nullptr;
    if (sqlite3_prepare_v2(database, sql, -1, &raw, nullptr) != SQLITE_OK) {
        error = sqlite3_errmsg(database);
        return {};
    }
    return Statement{raw};
}

[[nodiscard]] auto exec(sqlite3 *database, const char *sql, std::string &error) -> bool {
    char *message = nullptr;
    if (sqlite3_exec(database, sql, nullptr, nullptr, &message) != SQLITE_OK) {
        error = message != nullptr ? message : sqlite3_errmsg(database);
        sqlite3_free(message);
        return false;
    }
    return true;
}

void bind_text(sqlite3_stmt *statement, int index, const std::string &value) {
    sqlite3_bind_text(statement, index, value.data(), static_cast<int>(value.size()),
                      SQLITE_TRANSIENT);
}

[[nodiscard]] auto column_text(sqlite3_stmt *statement, int index) -> std::string {
    const auto *text = sqlite3_column_text(statement, index);
    const auto size = sqlite3_column_bytes(statement, index);
    if (text == nullptr) {
        return {};
    }
    return std::string{reinterpret_cast<const char *>(text), static_cast<std::size_t>(size)};
}

} // namespace

struct SessionLog::Impl {
    Database database;
    std::string error;
};

SessionLog::SessionLog(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

SessionLog::SessionLog(SessionLog &&other) noexcept = default;

auto SessionLog::operator=(SessionLog &&other) noexcept -> SessionLog & = default;

SessionLog::~SessionLog() = default;

auto SessionLog::open(const std::string &path) -> std::optional<SessionLog> {
    auto impl = std::make_unique<Impl>();
    sqlite3 *raw = nullptr;
    if (sqlite3_open_v2(path.c_str(), &raw, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) !=
        SQLITE_OK) {
        impl->error = raw != nullptr ? sqlite3_errmsg(raw) : "unable to open database";
        sqlite3_close(raw);
        return std::nullopt;
    }
    impl->database.reset(raw);

    if (!exec(raw, "PRAGMA journal_mode = WAL;", impl->error) ||
        !exec(raw, schema_sql, impl->error)) {
        return std::nullopt;
    }
    return SessionLog{std::move(impl)};
}

auto SessionLog::save(const SessionRecord &record) -> bool {
    auto &impl = *impl_;
    auto *database = impl.database.get();
    impl.error.clear();

    if (record.id.empty()) {
        impl.error = "session id must not be empty";
        return false;
    }

    if (!exec(database, "BEGIN IMMEDIATE;", impl.error)) {
        return false;
    }

    const auto rollback = [&]() {
        (void)exec(database, "ROLLBACK;", impl.error);
        return false;
    };

    {
        const auto statement =
            prepare(database,
                    "INSERT INTO sessions(id, seed, key, preset_json, taste_json, created_at) "
                    "VALUES(?, ?, ?, ?, ?, ?) "
                    "ON CONFLICT(id) DO UPDATE SET seed = excluded.seed, key = excluded.key, "
                    "preset_json = excluded.preset_json, taste_json = excluded.taste_json;",
                    impl.error);
        if (!statement) {
            return rollback();
        }
        const auto created_at = std::chrono::duration_cast<std::chrono::seconds>(
                                    std::chrono::system_clock::now().time_since_epoch())
                                    .count();
        sqlite3_bind_text(statement.get(), 1, record.id.data(), static_cast<int>(record.id.size()),
                          SQLITE_TRANSIENT);
        sqlite3_bind_int64(statement.get(), 2, static_cast<sqlite3_int64>(record.seed));
        bind_text(statement.get(), 3, record.key.to_string());
        bind_text(statement.get(), 4, encode_preset(record.preset));
        bind_text(statement.get(), 5, encode_taste(record.taste));
        sqlite3_bind_int64(statement.get(), 6, static_cast<sqlite3_int64>(created_at));
        if (sqlite3_step(statement.get()) != SQLITE_DONE) {
            impl.error = sqlite3_errmsg(database);
            return rollback();
        }
    }

    {
        const auto statement =
            prepare(database, "DELETE FROM progressions WHERE session_id = ?;", impl.error);
        if (!statement) {
            return rollback();
        }
        bind_text(statement.get(), 1, record.id);
        if (sqlite3_step(statement.get()) != SQLITE_DONE) {
            impl.error = sqlite3_errmsg(database);
            return rollback();
        }
    }

    {
        const auto statement =
            prepare(database, "DELETE FROM feedback WHERE session_id = ?;", impl.error);
        if (!statement) {
            return rollback();
        }
        bind_text(statement.get(), 1, record.id);
        if (sqlite3_step(statement.get()) != SQLITE_DONE) {
            impl.error = sqlite3_errmsg(database);
            return rollback();
        }
    }

    for (const auto &stored : record.progressions) {
        const auto statement =
            prepare(database,
                    "INSERT INTO progressions(session_id, ordinal, seed, kept, pinned, data) "
                    "VALUES(?, ?, ?, ?, ?, ?);",
                    impl.error);
        if (!statement) {
            return rollback();
        }
        bind_text(statement.get(), 1, record.id);
        sqlite3_bind_int(statement.get(), 2, stored.ordinal);
        sqlite3_bind_int64(statement.get(), 3, static_cast<sqlite3_int64>(stored.seed));
        sqlite3_bind_int(statement.get(), 4, stored.kept ? 1 : 0);
        sqlite3_bind_int(statement.get(), 5, stored.pinned ? 1 : 0);
        bind_text(statement.get(), 6, music::serialize(stored.progression));
        if (sqlite3_step(statement.get()) != SQLITE_DONE) {
            impl.error = sqlite3_errmsg(database);
            return rollback();
        }
    }

    for (std::size_t index = 0; index < record.feedback.size(); ++index) {
        const auto &event = record.feedback[index];
        const auto statement = prepare(
            database, "INSERT INTO feedback(session_id, ordinal, bar, button) VALUES(?, ?, ?, ?);",
            impl.error);
        if (!statement) {
            return rollback();
        }
        bind_text(statement.get(), 1, record.id);
        sqlite3_bind_int(statement.get(), 2, static_cast<int>(index));
        sqlite3_bind_int(statement.get(), 3, event.bar);
        bind_text(statement.get(), 4, std::string{taste::button_name(event.button)});
        if (sqlite3_step(statement.get()) != SQLITE_DONE) {
            impl.error = sqlite3_errmsg(database);
            return rollback();
        }
    }

    if (!exec(database, "COMMIT;", impl.error)) {
        return rollback();
    }
    return true;
}

auto SessionLog::load(std::string_view id) const -> std::optional<SessionRecord> {
    auto &impl = *impl_;
    auto *database = impl.database.get();
    impl.error.clear();

    const auto session_id = std::string{id};

    SessionRecord record;
    {
        const auto statement = prepare(
            database, "SELECT seed, key, preset_json, taste_json FROM sessions WHERE id = ?;",
            impl.error);
        if (!statement) {
            return std::nullopt;
        }
        bind_text(statement.get(), 1, session_id);
        const auto step = sqlite3_step(statement.get());
        if (step == SQLITE_DONE) {
            impl.error = "session not found";
            return std::nullopt;
        }
        if (step != SQLITE_ROW) {
            impl.error = sqlite3_errmsg(database);
            return std::nullopt;
        }

        record.id = session_id;
        record.seed = static_cast<std::uint64_t>(sqlite3_column_int64(statement.get(), 0));

        const auto key = music::parse_key(column_text(statement.get(), 1));
        const auto preset = decode_preset(column_text(statement.get(), 2));
        const auto taste = decode_taste(column_text(statement.get(), 3));
        if (!key.has_value() || !preset.has_value() || !taste.has_value()) {
            impl.error = "session row is malformed";
            return std::nullopt;
        }
        record.key = *key;
        record.preset = *preset;
        record.taste = *taste;
    }

    {
        const auto statement = prepare(database,
                                       "SELECT ordinal, seed, kept, pinned, data FROM progressions "
                                       "WHERE session_id = ? ORDER BY ordinal ASC;",
                                       impl.error);
        if (!statement) {
            return std::nullopt;
        }
        bind_text(statement.get(), 1, session_id);
        for (auto step = sqlite3_step(statement.get()); step == SQLITE_ROW;
             step = sqlite3_step(statement.get())) {
            const auto progression = music::deserialize(column_text(statement.get(), 4));
            if (!progression.has_value()) {
                impl.error = "stored progression is malformed";
                return std::nullopt;
            }
            record.progressions.push_back(StoredProgression{
                sqlite3_column_int(statement.get(), 0), *progression,
                static_cast<std::uint64_t>(sqlite3_column_int64(statement.get(), 1)),
                sqlite3_column_int(statement.get(), 2) != 0,
                sqlite3_column_int(statement.get(), 3) != 0});
        }
    }

    {
        const auto statement = prepare(
            database, "SELECT bar, button FROM feedback WHERE session_id = ? ORDER BY ordinal ASC;",
            impl.error);
        if (!statement) {
            return std::nullopt;
        }
        bind_text(statement.get(), 1, session_id);
        for (auto step = sqlite3_step(statement.get()); step == SQLITE_ROW;
             step = sqlite3_step(statement.get())) {
            const auto button = taste::parse_button(column_text(statement.get(), 1));
            if (!button.has_value()) {
                impl.error = "stored feedback button is unknown";
                return std::nullopt;
            }
            record.feedback.push_back(
                taste::FeedbackEvent{sqlite3_column_int(statement.get(), 0), *button});
        }
    }

    return record;
}

auto SessionLog::list_ids() const -> std::vector<std::string> {
    auto &impl = *impl_;
    std::vector<std::string> ids;

    const auto statement =
        prepare(impl.database.get(), "SELECT id FROM sessions ORDER BY created_at DESC, id ASC;",
                impl.error);
    if (!statement) {
        return ids;
    }
    for (auto step = sqlite3_step(statement.get()); step == SQLITE_ROW;
         step = sqlite3_step(statement.get())) {
        ids.push_back(column_text(statement.get(), 0));
    }
    return ids;
}

auto SessionLog::remove(std::string_view id) -> bool {
    auto &impl = *impl_;
    const auto statement =
        prepare(impl.database.get(), "DELETE FROM sessions WHERE id = ?;", impl.error);
    if (!statement) {
        return false;
    }
    const auto session_id = std::string{id};
    bind_text(statement.get(), 1, session_id);
    if (sqlite3_step(statement.get()) != SQLITE_DONE) {
        impl.error = sqlite3_errmsg(impl.database.get());
        return false;
    }
    return sqlite3_changes(impl.database.get()) > 0;
}

auto SessionLog::export_json(std::string_view id) const -> std::optional<std::string> {
    const auto record = load(id);
    if (!record.has_value()) {
        return std::nullopt;
    }
    return to_json(*record);
}

auto SessionLog::import_json(std::string_view json) -> std::optional<std::string> {
    auto record = from_json(json);
    if (!record.has_value()) {
        impl_->error = "import JSON is malformed";
        return std::nullopt;
    }
    if (!save(*record)) {
        return std::nullopt;
    }
    return record->id;
}

auto SessionLog::last_error() const -> std::string_view {
    return impl_->error;
}

} // namespace selfsynth::log
