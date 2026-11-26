#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static size_t build_csa_ies(uint8_t *out, uint8_t new_ch, uint8_t count) {
  uint8_t *p = out;
  *p++ = 0x25; *p++ = 0x03; *p++ = 0x01; *p++ = new_ch; *p++ = count;
  *p++ = 0x03; *p++ = 0x01; *p++ = new_ch;
  return (size_t)(p - out);
}

int main(void) {
  uint8_t ies[16] = {0};
  size_t n = build_csa_ies(ies, 6, 12);
  const uint8_t expected[8] = {0x25, 0x03, 0x01, 0x06, 0x0C, 0x03, 0x01, 0x06};
  assert(n == sizeof(expected));
  assert(memcmp(ies, expected, sizeof(expected)) == 0);
  printf("test_csa_frame: PASS\n");
  return 0;
}
