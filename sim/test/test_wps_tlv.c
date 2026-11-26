#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void parse_wps_tlvs(const uint8_t *buf, size_t len, char *dev, size_t dev_sz) {
  size_t off = 0;
  while (off + 4 <= len) {
    uint16_t type = ((uint16_t)buf[off] << 8) | buf[off + 1];
    uint16_t vlen = ((uint16_t)buf[off + 2] << 8) | buf[off + 3];
    if (off + 4 + vlen > len) break;
    if (type == 0x1011) {
      size_t n = vlen < dev_sz - 1 ? vlen : dev_sz - 1;
      memcpy(dev, buf + off + 4, n);
      dev[n] = '\0';
    }
    off += 4 + vlen;
  }
}

int main(void) {
  const uint8_t tlv[] = {
      0x10, 0x21, 0x00, 0x07, 'S', 'p', 'y', 'S', 'c', 'a', 'n',
      0x10, 0x11, 0x00, 0x0B, 'S', 'p', 'y', 'S', 'c', 'a', 'n', 'P', 'e', 'e', 'r',
  };
  char dev[32] = {0};
  parse_wps_tlvs(tlv, sizeof(tlv), dev, sizeof(dev));
  assert(strcmp(dev, "SpyScanPeer") == 0);
  printf("test_wps_tlv: PASS\n");
  return 0;
}
