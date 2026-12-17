#include "selfsynth/components/wasm_runtime.hpp"

#include <wasm_export.h>

#include <algorithm>
#include <cstring>
#include <mutex>

namespace selfsynth::components {
namespace {

/// Rounded-up interpreter stack/heap budgets for component modules.
constexpr std::uint32_t wasm_stack_size = 8192;
constexpr std::uint32_t wasm_heap_size = 0;
constexpr std::uint32_t wasm_bytes_per_page = 65536;
constexpr std::size_t wasm_error_size = 128;

struct RuntimeRef {
    std::mutex mutex{};
    int users{0};
};

auto global_runtime() -> RuntimeRef & {
    static RuntimeRef ref;
    return ref;
}

auto ensure_thread_env() -> bool {
    if (wasm_runtime_thread_env_inited()) {
        return true;
    }
    return wasm_runtime_init_thread_env();
}

} // namespace

struct WasmComponentRuntime::Impl {
    Impl() = default;
    std::vector<std::uint8_t> bytes{};
    wasm_module_t module{nullptr};
    wasm_module_inst_t instance{nullptr};
    wasm_exec_env_t exec_env{nullptr};
    wasm_function_inst_t process_func{nullptr};
    std::uint8_t *memory_base{nullptr};
    std::uint64_t memory_bytes{0};
    int max_frames{0};
    bool valid{false};
    // True only after prepare() succeeded; failure paths release inline, so
    // the destructor must not release twice.
    bool holds_runtime_ref{false};

    ~Impl() {
        if (exec_env != nullptr) {
            wasm_runtime_destroy_exec_env(exec_env);
        }
        if (instance != nullptr) {
            wasm_runtime_deinstantiate(instance);
        }
        if (module != nullptr) {
            wasm_runtime_unload(module);
        }
        if (holds_runtime_ref) {
            auto &ref = global_runtime();
            const std::lock_guard<std::mutex> lock{ref.mutex};
            if (--ref.users == 0) {
                wasm_runtime_destroy();
            }
        }
    }

    Impl(const Impl &) = delete;
    auto operator=(const Impl &) -> Impl & = delete;
};

WasmComponentRuntime::WasmComponentRuntime(std::vector<std::uint8_t> module_bytes)
    : impl_(std::make_unique<Impl>()) {
    impl_->bytes = std::move(module_bytes);
}

WasmComponentRuntime::~WasmComponentRuntime() = default;

auto WasmComponentRuntime::valid() const noexcept -> bool {
    return impl_ != nullptr && impl_->valid;
}

auto WasmComponentRuntime::prepare(double sample_rate, int max_frames) -> bool {
    if (impl_ == nullptr || impl_->bytes.empty() || !(sample_rate > 0.0) || max_frames <= 0) {
        return false;
    }
    if (impl_->valid) {
        return true;
    }

    {
        auto &ref = global_runtime();
        const std::lock_guard<std::mutex> lock{ref.mutex};
        if (ref.users == 0 && !wasm_runtime_init()) {
            return false;
        }
        ++ref.users;
    }
    // Balance the reference if any step below fails.
    bool loaded = false;
    const auto release_on_failure = [&]() {
        if (!loaded) {
            auto &ref = global_runtime();
            const std::lock_guard<std::mutex> lock{ref.mutex};
            if (--ref.users == 0) {
                wasm_runtime_destroy();
            }
        }
    };

    if (!ensure_thread_env()) {
        release_on_failure();
        return false;
    }

    char errors[wasm_error_size]{};
    impl_->module =
        wasm_runtime_load(impl_->bytes.data(), static_cast<std::uint32_t>(impl_->bytes.size()),
                          errors, static_cast<std::uint32_t>(sizeof(errors)));
    if (impl_->module == nullptr) {
        release_on_failure();
        return false;
    }

    // Sandbox gate: a component module must be fully self-contained. Any
    // import (WASI, host call, ...) rejects the module before instantiation.
    if (wasm_runtime_get_import_count(impl_->module) != 0) {
        wasm_runtime_unload(impl_->module);
        impl_->module = nullptr;
        release_on_failure();
        return false;
    }

    impl_->instance = wasm_runtime_instantiate(impl_->module, wasm_stack_size, wasm_heap_size,
                                               errors, static_cast<std::uint32_t>(sizeof(errors)));
    if (impl_->instance == nullptr) {
        wasm_runtime_unload(impl_->module);
        impl_->module = nullptr;
        release_on_failure();
        return false;
    }

    impl_->process_func = wasm_runtime_lookup_function(impl_->instance, "process");
    if (impl_->process_func == nullptr ||
        wasm_func_get_param_count(impl_->process_func, impl_->instance) != 3 ||
        wasm_func_get_result_count(impl_->process_func, impl_->instance) != 0) {
        wasm_runtime_deinstantiate(impl_->instance);
        wasm_runtime_unload(impl_->module);
        impl_->instance = nullptr;
        impl_->module = nullptr;
        release_on_failure();
        return false;
    }
    wasm_valkind_t params[3]{};
    wasm_func_get_param_types(impl_->process_func, impl_->instance, params);
    if (params[0] != WASM_I32 || params[1] != WASM_I32 || params[2] != WASM_I32) {
        wasm_runtime_deinstantiate(impl_->instance);
        wasm_runtime_unload(impl_->module);
        impl_->instance = nullptr;
        impl_->module = nullptr;
        release_on_failure();
        return false;
    }

    const auto memory = wasm_runtime_get_default_memory(impl_->instance);
    if (memory == nullptr) {
        wasm_runtime_deinstantiate(impl_->instance);
        wasm_runtime_unload(impl_->module);
        impl_->instance = nullptr;
        impl_->module = nullptr;
        release_on_failure();
        return false;
    }
    impl_->memory_base = static_cast<std::uint8_t *>(wasm_memory_get_base_address(memory));
    impl_->memory_bytes =
        wasm_memory_get_cur_page_count(memory) * wasm_memory_get_bytes_per_page(memory);

    // Both channels must fit in linear memory at once.
    const auto needed =
        static_cast<std::uint64_t>(max_frames) * sizeof(float) * 2U + wasm_bytes_per_page - 1U;
    if (impl_->memory_base == nullptr ||
        needed / wasm_bytes_per_page > impl_->memory_bytes / wasm_bytes_per_page) {
        wasm_runtime_deinstantiate(impl_->instance);
        wasm_runtime_unload(impl_->module);
        impl_->instance = nullptr;
        impl_->module = nullptr;
        release_on_failure();
        return false;
    }

    impl_->exec_env = wasm_runtime_create_exec_env(impl_->instance, wasm_stack_size);
    if (impl_->exec_env == nullptr) {
        wasm_runtime_deinstantiate(impl_->instance);
        wasm_runtime_unload(impl_->module);
        impl_->instance = nullptr;
        impl_->module = nullptr;
        release_on_failure();
        return false;
    }

    impl_->max_frames = max_frames;
    impl_->valid = true;
    impl_->holds_runtime_ref = true;
    loaded = true;
    return true;
}

void WasmComponentRuntime::process(std::span<float> left, std::span<float> right) noexcept {
    if (impl_ == nullptr || !impl_->valid || left.size() != right.size() || left.empty() ||
        static_cast<int>(left.size()) > impl_->max_frames) {
        return;
    }
    if (!ensure_thread_env()) {
        return;
    }
    const auto frames = static_cast<std::uint32_t>(left.size());
    const auto channel_bytes = static_cast<std::uint64_t>(frames) * sizeof(float);
    std::memmove (impl_->memory_base, left.data(), channel_bytes);
    std::memmove (impl_->memory_base + channel_bytes, right.data(), channel_bytes);

    std::uint32_t argv[3]{0, static_cast<std::uint32_t>(channel_bytes), frames};
    if (!wasm_runtime_call_wasm(impl_->exec_env, impl_->process_func, 3, argv)) {
        // Trap: leave the host buffers untouched so the block degrades to
        // passthrough, and retire the instance so the next block does too.
        impl_->valid = false;
        return;
    }

    std::memmove (left.data(), impl_->memory_base, channel_bytes);
    std::memmove (right.data(), impl_->memory_base + channel_bytes, channel_bytes);
}

} // namespace selfsynth::components
