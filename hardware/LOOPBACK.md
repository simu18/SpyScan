# SpyScan L2 Hardware Loopback Reproduction Guide

1. **Flash Coproc (ESP32-S3 DevKit):**
   ```bash
   idf.py -C firmware/coproc -p <COPROC_PORT> build flash
   ```
2. **Flash Peer (ESP32-S3 Camera Board built with `CONFIG_SPYSCAN_PEER=y`):**
   ```bash
   idf.py -C firmware/peer -p <PEER_PORT> build flash
   ```
   *(To return the Camera Board to normal handheld UI mode, flash `firmware/bringup`.)*
3. **Optional Sub-GHz loopback (M31):**
   Jumper `GPIO 9` (`PIN_CC1101_GDO0` TX) to `GPIO 6` (`PIN_CC1101_GDO2` RX) on the DevKit (per your Nov 11 wiring), or connect a CC1101 module per [WIRING_PLAN.md](WIRING_PLAN.md).
4. **Run L1 + L2 suite:**
   ```bash
   bash tools/e2/run_all.sh <COPROC_PORT> <PEER_PORT>
   ```
   Outputs JSON results and `junit.xml` in `results/`.
