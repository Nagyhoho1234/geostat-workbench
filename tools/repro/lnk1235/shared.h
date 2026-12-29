#include <cstdio>
// data COMDATs that every translation unit emits: a vtable, an inline variable, a double constant, a string literal
struct Shared { virtual ~Shared() {} virtual int v(int x) { return x + 7; } };
inline int shared_table[4] = {11, 22, 33, 44};
inline double scale(int x) { return x * 1.2345678; }
inline const char* label() { return "the shared string literal"; }
#define FN(name) __declspec(noinline) int name(int x) { Shared s; \
    std::printf("%s " #name " %d %f %d\n", label(), x, scale(x), shared_table[x & 3]); return s.v(x) + x + 1; }
