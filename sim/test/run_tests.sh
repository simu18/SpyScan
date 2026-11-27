#!/bin/sh
# PC tests for the hardware-independent modules. Usage: sh run_tests.sh
set -e
cd "$(dirname "$0")"
cc -O2 -Wall -Wextra -o tu test_ui_fsm.c ../wokwi/ui_fsm.c
cc -O2 -Wall -Wextra -o tc test_challenge.c ../wokwi/challenge.c ../wokwi/sim_sources.c -lm
cc -O2 -Wall -Wextra -o tg test_goertzel.c -lm
cc -O2 -Wall -Wextra -o ts test_seqdelta.c
cc -O2 -Wall -Wextra -o tp test_pmkid_kde.c
cc -O2 -Wall -Wextra -o tw test_wps_tlv.c
cc -O2 -Wall -Wextra -o tcsa test_csa_frame.c
cc -O2 -Wall -Wextra -I../../firmware/coproc/main -o tev test_ev1527.c ../../firmware/coproc/main/ook_decode.c
cc -O2 -Wall -Wextra -I../../firmware/bringup/main -I../../firmware/common -o turx test_uart_rx.c ../../firmware/bringup/main/uart_rx.c
./tu
./tc 12 5000
./tc 8 5000
./tg
./ts
./tp
./tw
./tcsa
./tev
./turx
python3 test_pcapng.py
python3 test_hc22000.py
rm -f tu tc tg ts tp tw tcsa tev turx
echo "ALL L1 C TESTS PASSED"
