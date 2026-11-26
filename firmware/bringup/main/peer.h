#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void peer_init(void);
bool peer_handle_command(const char *line);

#ifdef __cplusplus
}
#endif
