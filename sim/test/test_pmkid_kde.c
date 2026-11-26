#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int extract_pmkid(const uint8_t *eapol, size_t elen, uint8_t out_pmkid[16]) {
  if (elen < 99) return 0;
  uint16_t kd_len = ((uint16_t)eapol[97] << 8) | eapol[98];
  if (99 + kd_len > elen) return 0;
  const uint8_t *kd = eapol + 99;
  size_t off = 0;
  while (off + 2 <= kd_len) {
    uint8_t tag = kd[off];
    uint8_t len = kd[off + 1];
    if (off + 2 + len > kd_len) break;
    if (tag == 0xDD && len >= 20 &&
        kd[off + 2] == 0x00 && kd[off + 3] == 0x0F &&
        kd[off + 4] == 0xAC && kd[off + 5] == 0x04) {
      memcpy(out_pmkid, kd + off + 6, 16);
      return 1;
    }
    off += 2 + len;
  }
  return 0;
}

int main(void) {
  uint8_t eapol[128] = {0};
  eapol[97] = 0x00;
  eapol[98] = 22;
  uint8_t *kd = eapol + 99;
  kd[0] = 0xDD; kd[1] = 20;
  kd[2] = 0x00; kd[3] = 0x0F; kd[4] = 0xAC; kd[5] = 0x04;
  for (int i = 0; i < 16; i++) kd[6 + i] = (uint8_t)(0xA0 + i);

  uint8_t got[16] = {0};
  assert(extract_pmkid(eapol, sizeof(eapol), got) == 1);
  for (int i = 0; i < 16; i++) assert(got[i] == (uint8_t)(0xA0 + i));
  printf("test_pmkid_kde: PASS\n");
  return 0;
}
