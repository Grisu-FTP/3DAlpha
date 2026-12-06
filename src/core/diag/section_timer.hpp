#pragma once

// Named sections of the frame, timed on demand.
//
// `MC_SECTION("tick.scheduled")` at the top of a scope adds that scope's wall
// time to a counter of that name. It exists to answer "which step of a block
// break / a fluid spreading / a flight through new terrain costs the most",
// which a frame split into five stages cannot.
//
// **Compiled out unless `MC_PROFILE` is defined** (`make profile`): in a normal
// build `MC_SECTION` is an empty statement and shipping play pays nothing. In a
// profiling build a section with no clock installed is one load and one branch;
// the platform installs a clock only when asked (the Wii U build does it when
// `alpha/debug/profile` exists). The clock answers nanoseconds, or a negative number from any thread
// that should not be counted -- a worker's time overlaps the main thread's and
// summing them would make a frame look longer than it was.
//
// Sections nest and each is inclusive: `tick.scheduled` is inside `tick.total`.
// Per name it keeps this frame's total, and the period's total, call count and
// the single longest call, which is what separates "slow every time" from
// "slow once".
//
// Names are registered on first use; call sites are main-thread only, so the
// registry needs no lock.

#include "core/util/types.hpp"

namespace mc::diag {

using ClockFn = i64 (*)();

// Null turns every section off.
void setClock(ClockFn clock);
bool enabled();

int sectionSlot(const char* name);
void record(int slot, i64 nanos);

// Zeroes the per-frame totals. Call once at the top of a frame.
void frameBegin();
// The sections that cost most this frame, largest first, as one line.
// False when nothing was recorded.
bool formatFrame(char* out, usize outSize, int top);
// One line per section seen this period, in registration order: calls, average
// per frame, per call, and worst call. Walk `cursor` from 0; false at the end.
// `frames` is the number of frames in the period.
bool formatPeriod(int* cursor, u32 frames, char* out, usize outSize);
// Starts a new period.
void resetPeriod();

// Adds `nanos` to a section by name (for times measured elsewhere).
void recordNamed(const char* name, i64 nanos);

class Scoped {
public:
    explicit Scoped(int slot);
    ~Scoped();
    Scoped(const Scoped&) = delete;
    Scoped& operator=(const Scoped&) = delete;

private:
    int slot_;
    i64 start_;
};

}  // namespace mc::diag

#ifdef MC_PROFILE
#define MC_SECTION_CAT2(a, b) a##b
#define MC_SECTION_CAT(a, b) MC_SECTION_CAT2(a, b)
#define MC_SECTION(name)                                                          \
    static const int MC_SECTION_CAT(mcSlot, __LINE__) = ::mc::diag::sectionSlot(name); \
    ::mc::diag::Scoped MC_SECTION_CAT(mcScope, __LINE__)(MC_SECTION_CAT(mcSlot, __LINE__))
#else
#define MC_SECTION(name) ((void)0)
#endif
