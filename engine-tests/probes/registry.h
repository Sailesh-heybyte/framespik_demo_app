// Static registration for fpk_probe commands added by later editing ports.
//
// A probe file does this:
//
//   int editExample(int argc, char **argv) { ... return 0; }
//   FPK_PROBE("edit-example", editExample);
//
// argv is the same vector main received: argv[1] is the command name, and the
// probe's own arguments start at argv[2]. Existing commands in probe.cpp stay
// first. A name that is not one of those is looked up here.
#pragma once

#include <cstring>
#include <vector>

namespace fpk::probe {

using ProbeFn = int (*)(int argc, char **argv);

struct Entry {
    const char *name;
    ProbeFn fn;
};

inline std::vector<Entry> &registry() {
    static std::vector<Entry> entries;
    return entries;
}

struct Registrar {
    Registrar(const char *name, ProbeFn fn) { registry().push_back(Entry{name, fn}); }
};

// True when argv[1] is a registered name. status is that function's return code.
inline bool dispatch(int argc, char **argv, int &status) {
    if (argc < 2 || argv[1] == nullptr) return false;
    for (const Entry &entry : registry()) {
        if (std::strcmp(entry.name, argv[1]) == 0) {
            status = entry.fn(argc, argv);
            return true;
        }
    }
    return false;
}

}  // namespace fpk::probe

#define FPK_PROBE_JOIN_INNER(a, b) a##b
#define FPK_PROBE_JOIN(a, b) FPK_PROBE_JOIN_INNER(a, b)
#define FPK_PROBE(name, fn) \
    static ::fpk::probe::Registrar FPK_PROBE_JOIN(fpk_probe_reg_, __COUNTER__)((name), (fn));
