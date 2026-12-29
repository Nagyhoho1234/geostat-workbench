#include "shared.h"
int fa(int); int fb(int);
int main(int c, char**) {
    Shared s; std::printf("%s m %f %d\n", label(), scale(c), shared_table[c & 3] + s.v(c));
    std::printf("a brand new literal %d\n", c);          // the only change in the executable's own object
    return fa(c) + fb(c);
}
