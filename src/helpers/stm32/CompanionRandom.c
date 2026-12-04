#if defined(STM32_PLATFORM) && defined(MESH_STM32_COMPANION_LIFETIME_POLICY) && \
    MESH_STM32_COMPANION_LIFETIME_POLICY && \
    defined(MESH_STM32_MINI_NO_PROGRAM_EXIT) && MESH_STM32_MINI_NO_PROGRAM_EXIT

#include <stdint.h>
#include <stdlib.h>

// These bare-metal Companions use one foreground random stream. Keep the
// pinned newlib-nano rand/srand sequence without allocating per-thread state.
static uint64_t random_state = 1;

void srand(unsigned int seed) {
  random_state = seed;
}

int rand(void) {
  random_state = random_state * UINT64_C(6364136223846793005) + 1;
  return (int)((random_state >> 32) & RAND_MAX);
}

#endif
