#pragma once

#include "selfsynth/log/records.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace selfsynth::log {

/// SQLite-backed session store. Every save is one transaction, so a record and
/// its queryable projections (progressions, feedback, keep flags) can never
/// diverge. The store is local-first: no network, no telemetry.
class SessionLog {
  public:
    /// Opens or creates the database at `path` and applies the schema.
    [[nodiscard]] static auto open(const std::string &path) -> std::optional<SessionLog>;

    SessionLog(SessionLog &&other) noexcept;
    auto operator=(SessionLog &&other) noexcept -> SessionLog &;
    ~SessionLog();

    SessionLog(const SessionLog &) = delete;
    auto operator=(const SessionLog &) -> SessionLog & = delete;

    /// Inserts or replaces the whole session.
    [[nodiscard]] auto save(const SessionRecord &record) -> bool;

    [[nodiscard]] auto load(std::string_view id) const -> std::optional<SessionRecord>;
    [[nodiscard]] auto list_ids() const -> std::vector<std::string>;
    [[nodiscard]] auto remove(std::string_view id) -> bool;

    [[nodiscard]] auto export_json(std::string_view id) const -> std::optional<std::string>;
    /// Saves a record parsed from `export_json` output and returns its id.
    [[nodiscard]] auto import_json(std::string_view json) -> std::optional<std::string>;

    [[nodiscard]] auto last_error() const -> std::string_view;

  private:
    struct Impl;
    explicit SessionLog(std::unique_ptr<Impl> impl);

    std::unique_ptr<Impl> impl_;
};

} // namespace selfsynth::log
