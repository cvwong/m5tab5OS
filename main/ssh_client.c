#include "ssh_client.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "libssh2_config.h"
#include "libssh2.h"
#include "libssh2_sftp.h"

#define SSH_PATH_MAX 512
#define SSH_TASK_STACK (48 * 1024)
#define SSH_OUTPUT_SIZE (32 * 1024)
#define SSH_QUEUE_LENGTH 4
#define SSH_STATUS_MAX 192

typedef enum {
    SSH_OP_CONNECT = 0,
    SSH_OP_DISCONNECT,
    SSH_OP_EXEC,
    SSH_OP_UPLOAD,
    SSH_OP_DOWNLOAD,
} ssh_op_type_t;

typedef struct {
    ssh_op_type_t type;
    uint16_t port;
    char a[SSH_PATH_MAX];
    char b[SSH_PATH_MAX];
    char c[SSH_PATH_MAX];
} ssh_op_t;

static const char *TAG = "ssh_client";

static QueueHandle_t s_queue;
static TaskHandle_t s_task;
static SemaphoreHandle_t s_lock;
static uint8_t *s_output;
static size_t s_output_head;
static size_t s_output_tail;
static size_t s_output_count;
static char s_status[SSH_STATUS_MAX];
static volatile ssh_client_state_t s_state = SSH_STATE_DISCONNECTED;
static volatile bool s_busy;
static bool s_initialized;

static LIBSSH2_SESSION *s_session;
static LIBSSH2_SFTP *s_sftp;
static libssh2_socket_t s_socket = LIBSSH2_INVALID_SOCKET;

static int s_ansi_state;

static void *ssh_alloc(size_t bytes)
{
    void *memory = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (memory == NULL) {
        memory = malloc(bytes);
    }
    return memory;
}

static void set_busy(bool busy)
{
    s_busy = busy;
}

static void set_status(const char *text)
{
    if (s_lock == NULL) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_status, sizeof(s_status), "%s", text);
    xSemaphoreGive(s_lock);
}

static void set_status_format(const char *format, ...)
{
    char text[SSH_STATUS_MAX];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    set_status(text);
}

static void output_write_filtered(const char *data, size_t length)
{
    if (s_output == NULL || s_lock == NULL || length == 0) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < length; ++i) {
        if (s_output_count == SSH_OUTPUT_SIZE) {
            s_output_tail = (s_output_tail + 1) % SSH_OUTPUT_SIZE;
            s_output_count--;
        }
        s_output[s_output_head] = (uint8_t)data[i];
        s_output_head = (s_output_head + 1) % SSH_OUTPUT_SIZE;
        s_output_count++;
    }
    xSemaphoreGive(s_lock);
}

static void output_append(const void *data, size_t length)
{
    const uint8_t *input = (const uint8_t *)data;
    char filtered[256];
    size_t filtered_length = 0;
    for (size_t i = 0; i < length; ++i) {
        uint8_t byte = input[i];
        bool keep = false;
        switch (s_ansi_state) {
        case 0:
            if (byte == 0x1B) {
                s_ansi_state = 1;
            } else if (byte == '\r') {
                /* Ignore CR so CRLF becomes LF. */
            } else if (byte == '\n' || byte == '\t' || (byte >= 0x20 && byte != 0x7F)) {
                keep = true;
            }
            break;
        case 1:
            if (byte == '[') {
                s_ansi_state = 2;
            } else if (byte == ']') {
                s_ansi_state = 3;
            } else {
                s_ansi_state = 0;
            }
            break;
        case 2:
            if (byte >= 0x40 && byte <= 0x7E) {
                s_ansi_state = 0;
            }
            break;
        case 3:
            if (byte == 0x07) {
                s_ansi_state = 0;
            } else if (byte == 0x1B) {
                s_ansi_state = 4;
            }
            break;
        case 4:
            if (byte == '\\') {
                s_ansi_state = 0;
            } else {
                s_ansi_state = 3;
            }
            break;
        default:
            s_ansi_state = 0;
            break;
        }
        if (keep) {
            if (filtered_length == sizeof(filtered)) {
                output_write_filtered(filtered, filtered_length);
                filtered_length = 0;
            }
            filtered[filtered_length++] = (char)byte;
        }
    }
    if (filtered_length > 0) {
        output_write_filtered(filtered, filtered_length);
    }
}

static void output_append_text(const char *text)
{
    output_append(text, strlen(text));
}

static void output_append_line(const char *text)
{
    output_append_text(text);
    output_append_text("\n");
}

static void session_error(const char *prefix)
{
    char line[SSH_STATUS_MAX];
    if (s_session != NULL) {
        char *message = NULL;
        int message_length = 0;
        libssh2_session_last_error(s_session, &message, &message_length, 0);
        snprintf(line, sizeof(line), "%s: %.*s", prefix,
                 message != NULL ? message_length : 0,
                 message != NULL ? message : "unknown error");
    } else {
        snprintf(line, sizeof(line), "%s", prefix);
    }
    set_status(line);
    output_append_line(line);
    ESP_LOGE(TAG, "%s", line);
}

static void sftp_error(const char *prefix)
{
    char line[SSH_STATUS_MAX];
    if (s_sftp != NULL) {
        snprintf(line, sizeof(line), "%s (SFTP status %lu)", prefix,
                 libssh2_sftp_last_error(s_sftp));
    } else {
        snprintf(line, sizeof(line), "%s", prefix);
    }
    set_status(line);
    output_append_line(line);
    ESP_LOGE(TAG, "%s", line);
}

static libssh2_socket_t connect_tcp(const char *host, uint16_t port)
{
    char port_text[8];
    snprintf(port_text, sizeof(port_text), "%u", (unsigned)port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    struct addrinfo *result = NULL;
    if (getaddrinfo(host, port_text, &hints, &result) != 0) {
        set_status("Could not resolve the host");
        output_append_line("Could not resolve the host");
        return LIBSSH2_INVALID_SOCKET;
    }
    libssh2_socket_t socket_handle = LIBSSH2_INVALID_SOCKET;
    for (struct addrinfo *candidate = result; candidate != NULL;
         candidate = candidate->ai_next) {
        socket_handle = socket(candidate->ai_family, candidate->ai_socktype,
                              candidate->ai_protocol);
        if (socket_handle == LIBSSH2_INVALID_SOCKET) {
            continue;
        }
        if (connect(socket_handle, candidate->ai_addr, candidate->ai_addrlen) == 0) {
            break;
        }
        LIBSSH2_SOCKET_CLOSE(socket_handle);
        socket_handle = LIBSSH2_INVALID_SOCKET;
    }
    freeaddrinfo(result);
    if (socket_handle == LIBSSH2_INVALID_SOCKET) {
        set_status("Could not connect to the host");
        output_append_line("Could not connect to the host");
        return socket_handle;
    }
    struct timeval timeout = { .tv_sec = 45, .tv_usec = 0 };
    setsockopt(socket_handle, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(socket_handle, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    return socket_handle;
}

static void close_connection(void)
{
    if (s_sftp != NULL) {
        libssh2_sftp_shutdown(s_sftp);
        s_sftp = NULL;
    }
    if (s_session != NULL) {
        libssh2_session_disconnect(s_session, "Normal Shutdown");
        libssh2_session_free(s_session);
        s_session = NULL;
    }
    if (s_socket != LIBSSH2_INVALID_SOCKET) {
        LIBSSH2_SOCKET_CLOSE(s_socket);
        s_socket = LIBSSH2_INVALID_SOCKET;
    }
}

static void op_connect(const ssh_op_t *op)
{
    close_connection();
    s_state = SSH_STATE_CONNECTING;
    output_append_text("\n");
    s_ansi_state = 0;
    set_status_format("Connecting to %s:%u...", op->a, (unsigned)op->port);
    output_append_line("Connecting...");

    s_socket = connect_tcp(op->a, op->port);
    if (s_socket == LIBSSH2_INVALID_SOCKET) {
        s_state = SSH_STATE_ERROR;
        return;
    }
    s_session = libssh2_session_init();
    if (s_session == NULL) {
        set_status("Could not initialize the SSH session");
        output_append_line("Could not initialize the SSH session");
        close_connection();
        s_state = SSH_STATE_ERROR;
        return;
    }
    libssh2_session_set_blocking(s_session, 1);
    int rc;
    do {
        rc = libssh2_session_handshake(s_session, s_socket);
    } while (rc == LIBSSH2_ERROR_EAGAIN);
    if (rc != 0) {
        session_error("SSH handshake failed");
        close_connection();
        s_state = SSH_STATE_ERROR;
        return;
    }
    do {
        rc = libssh2_userauth_password(s_session, op->b, op->c);
    } while (rc == LIBSSH2_ERROR_EAGAIN);
    if (rc != 0) {
        session_error("SSH authentication failed");
        close_connection();
        s_state = SSH_STATE_ERROR;
        return;
    }
    s_state = SSH_STATE_CONNECTED;
    set_status_format("Connected to %s as %s", op->a, op->b);
    output_append_line("Connected");
}

static void op_disconnect(void)
{
    close_connection();
    s_state = SSH_STATE_DISCONNECTED;
    set_status("Not connected");
    output_append_line("Disconnected");
}

static LIBSSH2_SFTP *ensure_sftp(void)
{
    if (s_sftp == NULL && s_session != NULL) {
        s_sftp = libssh2_sftp_init(s_session);
    }
    if (s_sftp == NULL) {
        sftp_error("Could not start SFTP");
    }
    return s_sftp;
}

static void op_exec(const ssh_op_t *op)
{
    if (s_state != SSH_STATE_CONNECTED || s_session == NULL) {
        set_status("Not connected");
        output_append_line("Not connected");
        return;
    }
    if (op->a[0] == '\0') {
        set_status("Command is empty");
        return;
    }
    output_append_text("\n$ ");
    output_append_line(op->a);
    set_status("Running command...");

    LIBSSH2_CHANNEL *channel = NULL;
    int rc;
    do {
        channel = libssh2_channel_open_session(s_session);
    } while (channel == NULL && libssh2_session_last_errno(s_session) == LIBSSH2_ERROR_EAGAIN);
    if (channel == NULL) {
        session_error("Could not open an SSH channel");
        return;
    }
    libssh2_channel_handle_extended_data2(channel, LIBSSH2_CHANNEL_EXTENDED_DATA_MERGE);
    do {
        rc = libssh2_channel_exec(channel, op->a);
    } while (rc == LIBSSH2_ERROR_EAGAIN);
    if (rc != 0) {
        session_error("SSH command failed");
        libssh2_channel_free(channel);
        return;
    }

    char buffer[1024];
    for (;;) {
        ssize_t count = libssh2_channel_read(channel, buffer, sizeof(buffer));
        if (count > 0) {
            output_append(buffer, (size_t)count);
        } else if (count == 0) {
            if (libssh2_channel_eof(channel)) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(5));
        } else if (count == LIBSSH2_ERROR_EAGAIN) {
            vTaskDelay(pdMS_TO_TICKS(5));
        } else {
            session_error("Could not read command output");
            libssh2_channel_free(channel);
            return;
        }
    }
    do {
        rc = libssh2_channel_close(channel);
    } while (rc == LIBSSH2_ERROR_EAGAIN);
    int exit_status = libssh2_channel_get_exit_status(channel);
    libssh2_channel_free(channel);
    set_status_format("Command finished (exit %d)", exit_status);
    char line[48];
    snprintf(line, sizeof(line), "\n[exit %d]\n", exit_status);
    output_append_text(line);
}

static bool open_sftp_file_pair(const char *local_path, const char *remote_path,
                                bool upload, FILE **local_out,
                                LIBSSH2_SFTP_HANDLE **remote_out, uint64_t *remote_size)
{
    if (upload) {
        FILE *local = fopen(local_path, "rb");
        if (local == NULL) {
            set_status("Could not open the local file");
            output_append_line("Could not open the local file");
            return false;
        }
        LIBSSH2_SFTP *sftp = ensure_sftp();
        if (sftp == NULL) {
            fclose(local);
            return false;
        }
        LIBSSH2_SFTP_HANDLE *remote = libssh2_sftp_open(
            sftp, remote_path, LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT | LIBSSH2_FXF_TRUNC,
            0644);
        if (remote == NULL) {
            sftp_error("Could not open the remote file");
            fclose(local);
            return false;
        }
        *local_out = local;
        *remote_out = remote;
        return true;
    }

    LIBSSH2_SFTP *sftp = ensure_sftp();
    if (sftp == NULL) {
        return false;
    }
    LIBSSH2_SFTP_ATTRIBUTES attributes;
    if (libssh2_sftp_stat(sftp, remote_path, &attributes) == 0 &&
        (attributes.flags & LIBSSH2_SFTP_ATTR_SIZE)) {
        *remote_size = attributes.filesize;
    }
    LIBSSH2_SFTP_HANDLE *remote = libssh2_sftp_open(sftp, remote_path, LIBSSH2_FXF_READ, 0);
    if (remote == NULL) {
        sftp_error("Could not open the remote file");
        return false;
    }
    FILE *local = fopen(local_path, "wb");
    if (local == NULL) {
        set_status("Could not open the local file");
        output_append_line("Could not open the local file");
        libssh2_sftp_close(remote);
        return false;
    }
    *local_out = local;
    *remote_out = remote;
    return true;
}

static void sftp_progress(const char *verb, uint64_t done, uint64_t total)
{
    if (total > 0) {
        unsigned percent = (unsigned)((done * 100u) / total);
        if (percent > 100u) {
            percent = 100u;
        }
        set_status_format("%s... %u%%", verb, percent);
    } else {
        set_status_format("%s... %llu bytes", verb, (unsigned long long)done);
    }
}

static void op_upload(const ssh_op_t *op)
{
    if (s_state != SSH_STATE_CONNECTED || s_session == NULL) {
        set_status("Not connected");
        output_append_line("Not connected");
        return;
    }
    FILE *local = NULL;
    LIBSSH2_SFTP_HANDLE *remote = NULL;
    uint64_t remote_size = 0;
    if (!open_sftp_file_pair(op->a, op->b, true, &local, &remote, &remote_size)) {
        return;
    }
    fseek(local, 0, SEEK_END);
    long local_length = ftell(local);
    uint64_t size = local_length > 0 ? (uint64_t)local_length : 0;
    fseek(local, 0, SEEK_SET);
    set_status_format("Uploading %s...", op->b);

    char buffer[4096];
    uint64_t total = 0;
    uint64_t last_reported = 0;
    bool ok = true;
    for (;;) {
        size_t count = fread(buffer, 1, sizeof(buffer), local);
        if (count == 0) {
            break;
        }
        size_t sent = 0;
        while (sent < count) {
            ssize_t written = libssh2_sftp_write(remote, buffer + sent, count - sent);
            if (written == LIBSSH2_ERROR_EAGAIN) {
                vTaskDelay(pdMS_TO_TICKS(5));
                continue;
            }
            if (written < 0) {
                sftp_error("Upload failed");
                ok = false;
                break;
            }
            if (written == 0) {
                vTaskDelay(pdMS_TO_TICKS(5));
                continue;
            }
            sent += (size_t)written;
        }
        if (!ok) {
            break;
        }
        total += count;
        if (total - last_reported >= 256u * 1024u || total == size) {
            sftp_progress("Uploading", total, size);
            last_reported = total;
        }
    }
    fclose(local);
    int close_result = libssh2_sftp_close(remote);
    if (close_result != 0) {
        sftp_error("Could not close the remote file");
        ok = false;
    }
    if (ok) {
        set_status_format("Uploaded %llu bytes", (unsigned long long)total);
        char line[SSH_PATH_MAX + 32];
        snprintf(line, sizeof(line), "Uploaded %llu bytes to %s",
                 (unsigned long long)total, op->b);
        output_append_line(line);
    } else {
        libssh2_sftp_unlink(s_sftp, op->b);
    }
}

static void op_download(const ssh_op_t *op)
{
    if (s_state != SSH_STATE_CONNECTED || s_session == NULL) {
        set_status("Not connected");
        output_append_line("Not connected");
        return;
    }
    FILE *local = NULL;
    LIBSSH2_SFTP_HANDLE *remote = NULL;
    uint64_t remote_size = 0;
    if (!open_sftp_file_pair(op->b, op->a, false, &local, &remote, &remote_size)) {
        return;
    }
    set_status_format("Downloading %s...", op->a);

    char buffer[4096];
    uint64_t total = 0;
    uint64_t last_reported = 0;
    bool ok = true;
    for (;;) {
        ssize_t count = libssh2_sftp_read(remote, buffer, sizeof(buffer));
        if (count == 0) {
            break;
        }
        if (count == LIBSSH2_ERROR_EAGAIN) {
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        if (count < 0) {
            sftp_error("Download failed");
            ok = false;
            break;
        }
        if (fwrite(buffer, 1, (size_t)count, local) != (size_t)count) {
            set_status("Could not write the local file");
            output_append_line("Could not write the local file");
            ok = false;
            break;
        }
        total += (uint64_t)count;
        if (total - last_reported >= 256u * 1024u || (remote_size > 0 && total == remote_size)) {
            sftp_progress("Downloading", total, remote_size);
            last_reported = total;
        }
    }
    if (fclose(local) != 0) {
        set_status("Could not close the local file");
        ok = false;
    }
    if (libssh2_sftp_close(remote) != 0) {
        sftp_error("Could not close the remote file");
        ok = false;
    }
    if (ok) {
        set_status_format("Downloaded %llu bytes", (unsigned long long)total);
        char line[SSH_PATH_MAX + 32];
        snprintf(line, sizeof(line), "Downloaded %llu bytes to %s",
                 (unsigned long long)total, op->b);
        output_append_line(line);
    } else {
        remove(op->b);
    }
}

static void ssh_worker_task(void *arg)
{
    (void)arg;
    for (;;) {
        ssh_op_t op;
        if (xQueueReceive(s_queue, &op, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        set_busy(true);
        switch (op.type) {
        case SSH_OP_CONNECT:
            op_connect(&op);
            break;
        case SSH_OP_DISCONNECT:
            op_disconnect();
            break;
        case SSH_OP_EXEC:
            op_exec(&op);
            break;
        case SSH_OP_UPLOAD:
            op_upload(&op);
            break;
        case SSH_OP_DOWNLOAD:
            op_download(&op);
            break;
        default:
            break;
        }
        set_busy(false);
    }
}

static bool queue_operation(const ssh_op_t *operation)
{
    if (!ssh_client_init()) {
        return false;
    }
    return xQueueSend(s_queue, operation, 0) == pdTRUE;
}

bool ssh_client_init(void)
{
    if (s_initialized) {
        return s_task != NULL;
    }
    s_initialized = true;
    if (libssh2_init(0) != 0) {
        s_initialized = false;
        return false;
    }
    s_lock = xSemaphoreCreateMutex();
    s_queue = xQueueCreate(SSH_QUEUE_LENGTH, sizeof(ssh_op_t));
    s_output = (uint8_t *)ssh_alloc(SSH_OUTPUT_SIZE);
    if (s_lock == NULL || s_queue == NULL || s_output == NULL) {
        if (s_queue != NULL) {
            vQueueDelete(s_queue);
            s_queue = NULL;
        }
        if (s_lock != NULL) {
            vSemaphoreDelete(s_lock);
            s_lock = NULL;
        }
        free(s_output);
        s_output = NULL;
        s_initialized = false;
        return false;
    }
    set_status("Not connected");
    BaseType_t created = xTaskCreateWithCaps(ssh_worker_task, "ssh_client", SSH_TASK_STACK,
                                             NULL, 5, &s_task,
                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (created != pdPASS) {
        created = xTaskCreate(ssh_worker_task, "ssh_client", SSH_TASK_STACK, NULL, 5, &s_task);
    }
    if (created != pdPASS) {
        s_task = NULL;
        s_initialized = false;
        return false;
    }
    return true;
}

bool ssh_client_connect(const char *host, uint16_t port, const char *username,
                        const char *password)
{
    if (host == NULL || host[0] == '\0' || username == NULL || username[0] == '\0' ||
        password == NULL || port == 0) {
        return false;
    }
    ssh_op_t op = { .type = SSH_OP_CONNECT, .port = port };
    if (strlen(host) >= sizeof(op.a) || strlen(username) >= sizeof(op.b) ||
        strlen(password) >= sizeof(op.c)) {
        return false;
    }
    snprintf(op.a, sizeof(op.a), "%s", host);
    snprintf(op.b, sizeof(op.b), "%s", username);
    snprintf(op.c, sizeof(op.c), "%s", password);
    return queue_operation(&op);
}

void ssh_client_disconnect(void)
{
    ssh_op_t op = { .type = SSH_OP_DISCONNECT };
    (void)queue_operation(&op);
}

bool ssh_client_exec(const char *command)
{
    if (command == NULL || command[0] == '\0' || strlen(command) >= SSH_PATH_MAX) {
        return false;
    }
    ssh_op_t op = { .type = SSH_OP_EXEC };
    snprintf(op.a, sizeof(op.a), "%s", command);
    return queue_operation(&op);
}

bool ssh_client_sftp_upload(const char *local_path, const char *remote_path)
{
    if (local_path == NULL || remote_path == NULL || local_path[0] == '\0' ||
        remote_path[0] == '\0' || strlen(local_path) >= SSH_PATH_MAX ||
        strlen(remote_path) >= SSH_PATH_MAX) {
        return false;
    }
    ssh_op_t op = { .type = SSH_OP_UPLOAD };
    snprintf(op.a, sizeof(op.a), "%s", local_path);
    snprintf(op.b, sizeof(op.b), "%s", remote_path);
    return queue_operation(&op);
}

bool ssh_client_sftp_download(const char *remote_path, const char *local_path)
{
    if (local_path == NULL || remote_path == NULL || local_path[0] == '\0' ||
        remote_path[0] == '\0' || strlen(local_path) >= SSH_PATH_MAX ||
        strlen(remote_path) >= SSH_PATH_MAX) {
        return false;
    }
    ssh_op_t op = { .type = SSH_OP_DOWNLOAD };
    snprintf(op.a, sizeof(op.a), "%s", remote_path);
    snprintf(op.b, sizeof(op.b), "%s", local_path);
    return queue_operation(&op);
}

void ssh_client_clear_output(void)
{
    if (s_lock == NULL) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_output_head = 0;
    s_output_tail = 0;
    s_output_count = 0;
    xSemaphoreGive(s_lock);
}

size_t ssh_client_read_output(char *buffer, size_t capacity)
{
    if (buffer == NULL || capacity == 0 || s_lock == NULL) {
        return 0;
    }
    size_t maximum = capacity - 1;
    size_t output = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    while (output < maximum && s_output_count > 0) {
        buffer[output++] = (char)s_output[s_output_tail];
        s_output_tail = (s_output_tail + 1) % SSH_OUTPUT_SIZE;
        s_output_count--;
    }
    xSemaphoreGive(s_lock);
    buffer[output] = '\0';
    return output;
}

bool ssh_client_is_busy(void)
{
    return s_busy;
}

ssh_client_state_t ssh_client_state(void)
{
    return s_state;
}

void ssh_client_get_status(char *buffer, size_t capacity)
{
    if (buffer == NULL || capacity == 0) {
        return;
    }
    if (s_lock == NULL) {
        buffer[0] = '\0';
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(buffer, capacity, "%s", s_status);
    xSemaphoreGive(s_lock);
}
