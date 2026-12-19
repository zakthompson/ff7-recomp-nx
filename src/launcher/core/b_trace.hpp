// b_trace.hpp: #118 diagnostics for Quick Launch's B sampling (evidence only: the decision never reads this). Each sample
// keeps the PadState's readings and, straight from HID shared memory, the latest npad state for the handheld and player 1
// ids, so a console run shows which source (if any) ever saw B. Pure (no libnx): the host tests the summary text.
#pragma once

#include <cstdio>
#include <type_traits>

namespace ff7l::Play {

constexpr unsigned long long kBButton = 1ull << 1;   // HidNpadButton_B (libnx: BIT(1))

// the latest npad state of one id read from shared memory; have = a state was read (the id's style set was non-empty)
struct BSrcReading {
    unsigned long long sampling = 0;
    unsigned long long buttons = 0;
    unsigned attributes = 0;
    unsigned style = 0;
    bool have = false;
    char via = '-';   // the lifo read: H handheld, F full key, D joy dual, L joy left, R joy right (the first style bit set, in that order); - none
    bool same_as(const BSrcReading &o) const {   // sampling_number is left out: it advances on its own
        return buttons == o.buttons && attributes == o.attributes && style == o.style && have == o.have && via == o.via;
    }
};

struct BTraceSample {
    unsigned ms = 0;                       // since the first sample
    unsigned long long pad_buttons = 0;    // padGetButtons (raw)
    unsigned pad_style = 0;                // padGetStyleSet
    unsigned pad_attributes = 0;           // padGetAttributes
    bool pad_connected = false;            // padIsConnected
    BSrcReading hh;                        // HidNpadIdType_Handheld
    BSrcReading p1;                        // HidNpadIdType_No1
    bool same_as(const BTraceSample &o) const {
        return pad_buttons == o.pad_buttons && pad_style == o.pad_style && pad_attributes == o.pad_attributes &&
               pad_connected == o.pad_connected && hh.same_as(o.hh) && p1.same_as(o.p1);
    }
};

// the other npad ids (No2..No8, Other), kept as totals only: a B on an id the pad does not read must not look "masked"
struct BIdTotals {
    unsigned style_or = 0;
    unsigned long long buttons_or = 0;
    unsigned have_samples = 0;
    char via = '-';   // the last lifo read
};

// the ids BTrace::other covers, in index order
inline const char *b_other_name(unsigned i) {
    static const char *const names[] = {"No2", "No3", "No4", "No5", "No6", "No7", "No8", "Other"};
    return i < 8 ? names[i] : "?";
}

// Fixed-size and zero-initialised (file-scope use: constant-initialised). Past kCap samples only the totals, the last
// sample and the change count keep going.
struct BTrace {
    static constexpr unsigned kCap = 256;
    static constexpr unsigned kMaxChangeLines = 24;
    BTraceSample s[kCap];
    unsigned n = 0;                        // stored (<= kCap)
    unsigned total = 0;                    // all samples added
    unsigned changes = 0;                  // samples that differed from the one before (all, stored or not)
    static constexpr unsigned kOtherIds = 8;
    BIdTotals other[kOtherIds];            // No2..No8, Other
    // the environment at the first sample (taken before the log opens, so it is logged with the summary)
    bool env_set = false;
    int env_shm = 0, env_operation_mode = 0, env_focus = 0;
    BTraceSample last;
    bool have_last = false;
    unsigned long long or_pad = 0, or_hh = 0, or_p1 = 0;
    bool adv_hh = false, adv_p1 = false;   // sampling_number moved between two samples

    void set_env(bool shm_mapped, int operation_mode, int focus) {
        env_set = true; env_shm = shm_mapped ? 1 : 0; env_operation_mode = operation_mode; env_focus = focus;
    }
    void add_other(unsigned i, const BSrcReading &r) {
        if (i >= kOtherIds) return;
        other[i].style_or |= r.style; other[i].buttons_or |= r.buttons;
        if (r.have) { ++other[i].have_samples; other[i].via = r.via; }
    }
    void add(const BTraceSample &x) {
        if (have_last) {
            if (!x.same_as(last)) ++changes;
            if (x.hh.have && last.hh.have && x.hh.sampling != last.hh.sampling) adv_hh = true;
            if (x.p1.have && last.p1.have && x.p1.sampling != last.p1.sampling) adv_p1 = true;
        }
        or_pad |= x.pad_buttons; or_hh |= x.hh.buttons; or_p1 |= x.p1.buttons;
        if (n < kCap) s[n++] = x;
        last = x; have_last = true; ++total;
    }
};

// file-scope BTrace objects must stay constant-initialised (no startup initialiser) and need no exit-time destructor
static_assert(std::is_trivially_destructible<BTrace>::value, "BTrace must not need an exit-time destructor");

inline int format_b_sample(char *out, unsigned cap, const char *tag, unsigned index, const BTraceSample &x) {
    return snprintf(out, cap,
        "nx: launcher: quick-b: %s #%u t=%ums pad=0x%llx conn=%d style=0x%x attr=0x%x | hh style=0x%x via=%c have=%d n=%llu b=0x%llx a=0x%x"
        " | p1 style=0x%x via=%c have=%d n=%llu b=0x%llx a=0x%x",
        tag, index, x.ms, x.pad_buttons, x.pad_connected ? 1 : 0, x.pad_style, x.pad_attributes,
        x.hh.style, x.hh.via, x.hh.have ? 1 : 0, x.hh.sampling, x.hh.buttons, x.hh.attributes,
        x.p1.style, x.p1.via, x.p1.have ? 1 : 0, x.p1.sampling, x.p1.buttons, x.p1.attributes);
}

// emit(line, ctx) once per line: the first sample, each change (up to kMaxChangeLines, the first sample is not a change),
// the last sample (when not already shown), then the ORs and whether sampling_number advanced.
template <class Emit>
void summarize_b_trace(const BTrace &t, Emit &&emit)
{
    char line[320];
    if (t.total == 0) { emit("nx: launcher: quick-b: no samples"); return; }
    format_b_sample(line, sizeof line, "first", 0, t.s[0]);
    emit(line);
    if (t.env_set) {
        snprintf(line, sizeof line,
            "nx: launcher: quick-b: environment at the first sample: hid shared memory %s; applet operation mode %d (0 handheld, 1 console);"
            " focus state %d (libnx 4.12 has no hidGetHandheldMode)",
            t.env_shm ? "mapped" : "NULL", t.env_operation_mode, t.env_focus);
        emit(line);
    }
    unsigned shown = 0, changes_seen = 0, last_shown = 0;
    for (unsigned i = 1; i < t.n; i++) {
        if (t.s[i].same_as(t.s[i - 1])) continue;
        ++changes_seen;
        if (shown < BTrace::kMaxChangeLines) {
            format_b_sample(line, sizeof line, "change", i, t.s[i]);
            emit(line);
            ++shown;
            last_shown = i;
        }
    }
    if (changes_seen > shown || t.changes > changes_seen) {
        snprintf(line, sizeof line, "nx: launcher: quick-b: %u more change(s) not listed", t.changes - shown);
        emit(line);
    }
    if (t.total > 1 && !(t.n == t.total && last_shown == t.n - 1)) {
        format_b_sample(line, sizeof line, "last", t.total - 1, t.last);
        emit(line);
    }
    {   // the ids the pad does not read: one line, the ids that reported a style or a button only
        char ids[240]; unsigned len = 0; ids[0] = 0;
        for (unsigned i = 0; i < BTrace::kOtherIds; i++) {
            const BIdTotals &o = t.other[i];
            if (o.style_or == 0 && o.buttons_or == 0 && o.have_samples == 0) continue;
            const int w = snprintf(ids + len, sizeof ids - len, " %s(style=0x%x via=%c states=%u buttons OR=0x%llx B=%d)",
                                   b_other_name(i), o.style_or, o.via, o.have_samples, o.buttons_or, (o.buttons_or & kBButton) != 0);
            if (w < 0 || (unsigned)w >= sizeof ids - len) break;
            len += (unsigned)w;
        }
        snprintf(line, sizeof line, "nx: launcher: quick-b: other ids (No2..No8, Other):%s",
                 len ? ids : " none reported a style or a button");
        emit(line);
    }
    snprintf(line, sizeof line,
        "nx: launcher: quick-b: %u samples, %u changes; B seen: pad=%d hh=%d p1=%d; buttons OR: pad=0x%llx hh=0x%llx p1=0x%llx;"
        " sampling_number advanced: hh=%d p1=%d",
        t.total, t.changes, (t.or_pad & kBButton) != 0, (t.or_hh & kBButton) != 0, (t.or_p1 & kBButton) != 0,
        t.or_pad, t.or_hh, t.or_p1, t.adv_hh ? 1 : 0, t.adv_p1 ? 1 : 0);
    emit(line);
}

}  // namespace ff7l::Play
