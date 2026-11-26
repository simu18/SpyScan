#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "ook_decode.h"

int main(void) {
  /* Synthesise EV1527: T=300us, sync=(300, 9300), 24 bits = 0xA55A0F */
  uint16_t hi[25], lo[25];
  hi[0] = 300;
  lo[0] = 9300;
  uint32_t expected = 0xA55A0FUL;
  for (int b = 0; b < 24; b++) {
    int bit = (expected >> (23 - b)) & 1;
    if (bit) {
      hi[1 + b] = 900;
      lo[1 + b] = 300;
    } else {
      hi[1 + b] = 300;
      lo[1 + b] = 900;
    }
  }
  uint32_t got = 0;
  assert(ook_decode_ev1527(hi, lo, 25, &got));
  assert(got == expected);
  printf("test_ev1527: PASS (0x%06X)\n", (unsigned)got);
  return 0;
}
