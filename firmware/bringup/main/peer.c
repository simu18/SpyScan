#include <stdbool.h>
#include "peer.h"
#include "sdkconfig.h"

#ifdef CONFIG_SPYSCAN_PEER
void peer_init(void) {}
bool peer_handle_command(const char *line) {
    (void)line;
    return false;
}
#else
void peer_init(void) {}
bool peer_handle_command(const char *line) {
    (void)line;
    return false;
}
#endif
