#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    SSH_STATE_DISCONNECTED = 0,
    SSH_STATE_CONNECTING,
    SSH_STATE_CONNECTED,
    SSH_STATE_ERROR,
} ssh_client_state_t;

bool ssh_client_init(void);
bool ssh_client_connect(const char *host, uint16_t port, const char *username,
                        const char *password);
void ssh_client_disconnect(void);
bool ssh_client_exec(const char *command);
bool ssh_client_sftp_upload(const char *local_path, const char *remote_path);
bool ssh_client_sftp_download(const char *remote_path, const char *local_path);

void ssh_client_clear_output(void);
size_t ssh_client_read_output(char *buffer, size_t capacity);
bool ssh_client_is_busy(void);
ssh_client_state_t ssh_client_state(void);
void ssh_client_get_status(char *buffer, size_t capacity);
