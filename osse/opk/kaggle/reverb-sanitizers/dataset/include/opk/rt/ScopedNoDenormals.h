#pragma once

namespace opk::rt {

// Flush-to-zero / denormals-are-zero guard for the audio thread.
// Construct at the top of process(); the previous FP control word is
// restored on scope exit. x86/x64 implemented; other architectures are a
// no-op until they get a verified implementation.
class ScopedNoDenormals {
  public:
    ScopedNoDenormals() noexcept;
    ~ScopedNoDenormals() noexcept;

    ScopedNoDenormals(const ScopedNoDenormals&) = delete;
    ScopedNoDenormals& operator=(const ScopedNoDenormals&) = delete;

  private:
    unsigned int saved_ = 0;
};

} // namespace opk::rt
