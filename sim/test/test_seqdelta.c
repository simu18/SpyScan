#include <assert.h>
#include <stdint.h>
#include <stdio.h>

static int16_t seq_delta(uint16_t seq, uint16_t expect) {
  int16_t d = (int16_t)((seq - expect + 0x1000) % 0x1000);
  if (d > 0x0800) d -= 0x1000;
  return d;
}

int main(void) {
  assert(seq_delta(4, 4090) == 10);
  assert(seq_delta(4090, 4) == -10);
  assert(seq_delta(100, 300) == -200);
  assert(seq_delta(100, 300) < -64);
  printf("test_seqdelta: PASS\n");
  return 0;
}
