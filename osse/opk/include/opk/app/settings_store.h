#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace opk::app {

// Message-thread key/value store backing app preferences. Values are strings;
// callers own their encoding (JSON, numbers, paths). Never touched from the
// audio thread.
class SettingsStore {
  public:
    virtual ~SettingsStore() = default;

    virtual std::optional<std::string> get(std::string_view key) const = 0;
    virtual void set(std::string_view key, std::string value) = 0;
    virtual void remove(std::string_view key) = 0;

    // Explicit I/O so the app decides when the disk is touched.
    virtual bool load(std::string* error) = 0;
    virtual bool save(std::string* error) const = 0;
};

// File-backed implementation. The file format is the backend's own; callers
// only see the key/value contract.
std::unique_ptr<SettingsStore> createSettingsStore(std::string filePath);

} // namespace opk::app
