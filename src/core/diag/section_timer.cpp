#include "core/diag/section_timer.hpp"

#include <cstdio>
#include <cstring>

namespace mc::diag {
namespace {

constexpr int kMaxSections = 128;

struct Entry {
    const char* name = nullptr;
    i64 frameNanos = 0;
    i64 periodNanos = 0;
    i64 worstNanos = 0;
    u32 calls = 0;
};

ClockFn g_clock = nullptr;
Entry g_entries[kMaxSections];
int g_count = 0;

double millis(i64 nanos)
{
    return double(nanos) / 1e6;
}

}  // namespace

void setClock(ClockFn clock)
{
    g_clock = clock;
}

bool enabled()
{
    return g_clock != nullptr;
}

int sectionSlot(const char* name)
{
    for (int i = 0; i < g_count; ++i) {
        if (std::strcmp(g_entries[i].name, name) == 0) {
            return i;
        }
    }
    if (g_count >= kMaxSections) {
        return kMaxSections - 1;
    }
    g_entries[g_count].name = name;
    return g_count++;
}

void record(int slot, i64 nanos)
{
    Entry& e = g_entries[slot];
    e.frameNanos += nanos;
    e.periodNanos += nanos;
    ++e.calls;
    if (nanos > e.worstNanos) {
        e.worstNanos = nanos;
    }
}

void recordNamed(const char* name, i64 nanos)
{
    if (g_clock != nullptr && nanos >= 0) {
        record(sectionSlot(name), nanos);
    }
}

void frameBegin()
{
    for (int i = 0; i < g_count; ++i) {
        g_entries[i].frameNanos = 0;
    }
}

bool formatFrame(char* out, usize outSize, int top)
{
    bool taken[kMaxSections] = {};
    usize used = 0;
    int shown = 0;
    out[0] = '\0';
    for (; shown < top; ++shown) {
        int best = -1;
        for (int i = 0; i < g_count; ++i) {
            if (!taken[i] && g_entries[i].frameNanos > 0
                && (best < 0 || g_entries[i].frameNanos > g_entries[best].frameNanos)) {
                best = i;
            }
        }
        if (best < 0) {
            break;
        }
        taken[best] = true;
        const int n = std::snprintf(out + used, outSize - used, "%s%s %.2f", shown ? ", " : "",
                                    g_entries[best].name, millis(g_entries[best].frameNanos));
        if (n < 0 || usize(n) >= outSize - used) {
            break;
        }
        used += usize(n);
    }
    return shown > 0;
}

bool formatPeriod(int* cursor, u32 frames, char* out, usize outSize)
{
    while (*cursor < g_count) {
        const Entry& e = g_entries[(*cursor)++];
        if (e.calls == 0) {
            continue;
        }
        const double perFrame = frames > 0 ? millis(e.periodNanos) / double(frames) : 0.0;
        std::snprintf(out, outSize,
                      "  sect %-24s %7u calls  %8.3f ms/frame  %8.4f ms/call  worst %8.3f ms",
                      e.name, unsigned(e.calls), perFrame, millis(e.periodNanos) / double(e.calls),
                      millis(e.worstNanos));
        return true;
    }
    return false;
}

void resetPeriod()
{
    for (int i = 0; i < g_count; ++i) {
        g_entries[i].periodNanos = 0;
        g_entries[i].worstNanos = 0;
        g_entries[i].calls = 0;
    }
}

Scoped::Scoped(int slot) : slot_(slot), start_(g_clock != nullptr ? g_clock() : -1) {}

Scoped::~Scoped()
{
    if (start_ >= 0) {
        const i64 end = g_clock();
        if (end >= 0) {
            record(slot_, end - start_);
        }
    }
}

}  // namespace mc::diag
