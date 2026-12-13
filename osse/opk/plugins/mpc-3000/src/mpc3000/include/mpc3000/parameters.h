#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace mpc3000 {

struct ParamSpec {
  std::string id;
  std::string label;
  std::string group;
  std::string unit;
  double min = 0.0;
  double max = 1.0;
  double def = 0.0;
  double step = 0.0;
  int decimals = 0;
  bool bipolar = false;
  bool log = false;
};

// Mirrors ui/src/types/protocol.ts. This is the single source of truth on the
// C++ side; keep it in sync with the UI catalogue.
class ParameterStore {
public:
  ParameterStore();

  const std::vector<ParamSpec>& specs() const { return m_specs; }
  const ParamSpec* find(const std::string& id) const;

  double getNormalized(const std::string& id) const;
  double getReal(const std::string& id) const;
  void setNormalized(const std::string& id, double value);
  void setReal(const std::string& id, double value);

  std::string format(const std::string& id) const;

  /** Increments on every value change. A reader that mirrors this store (the
      plugin's host-automation surface) can skip work when nothing moved. */
  uint64_t revision() const noexcept { return m_revision.load(std::memory_order_acquire); }

private:
  void add(const ParamSpec& spec);
  void bumpRevision() noexcept { m_revision.fetch_add(1, std::memory_order_release); }

  std::atomic<uint64_t> m_revision{0};
  std::vector<ParamSpec> m_specs;
  std::unordered_map<std::string, std::size_t> m_index;
  std::vector<double> m_values; // normalized
};

} // namespace mpc3000
