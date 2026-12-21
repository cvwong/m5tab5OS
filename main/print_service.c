#include "print_service.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb_printer.h"

#define PRINT_PATH_MAX 512
#define PRINT_ADDRESS_MAX 256
#define PRINT_HOST_MAX 128
#define PRINT_URL_PATH_MAX 128
#define PRINT_MAX_DOCUMENT (12u * 1024u * 1024u)
#define PRINT_MAX_TEXT (512u * 1024u)
#define PRINT_MAX_PAGES 128
#define PRINT_LINES_PER_PAGE 52
#define PRINT_MAX_COLUMNS 90
#define PRINT_TASK_STACK (24 * 1024)
#define PRINT_QUEUE_LENGTH 2
#define PRINT_STATUS_MAX 192
#define PRINT_IPP_ATTRIBUTES_MAX 1024

static const char *TAG = "print_service";

typedef struct {
    bool usb;
    bool test_page;
    char address[PRINT_ADDRESS_MAX];
    char file_path[PRINT_PATH_MAX];
} print_job_t;

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
} dynbuf_t;

typedef struct {
    dynbuf_t content;
    int lines;
} pdf_page_t;

typedef struct {
    char host[PRINT_HOST_MAX];
    uint16_t port;
    char path[PRINT_URL_PATH_MAX];
} printer_target_t;

static QueueHandle_t s_queue;
static TaskHandle_t s_task;
static SemaphoreHandle_t s_status_lock;
static volatile print_state_t s_state = PRINT_STATE_IDLE;
static volatile bool s_busy;
static char s_status[PRINT_STATUS_MAX];

static void set_status(const char *text)
{
    if (s_status_lock == NULL) {
        return;
    }
    xSemaphoreTake(s_status_lock, portMAX_DELAY);
    snprintf(s_status, sizeof(s_status), "%s", text);
    xSemaphoreGive(s_status_lock);
}

void print_service_get_status(char *buffer, size_t capacity)
{
    if (buffer == NULL || capacity == 0) {
        return;
    }
    if (s_status_lock == NULL) {
        buffer[0] = '\0';
        return;
    }
    xSemaphoreTake(s_status_lock, portMAX_DELAY);
    snprintf(buffer, capacity, "%s", s_status);
    xSemaphoreGive(s_status_lock);
}

print_state_t print_service_state(void)
{
    return s_state;
}

bool print_service_is_busy(void)
{
    return s_busy;
}

static void dyn_free(dynbuf_t *buffer)
{
    free(buffer->data);
    buffer->data = NULL;
    buffer->length = 0;
    buffer->capacity = 0;
}

static bool dyn_reserve(dynbuf_t *buffer, size_t extra)
{
    if (extra > SIZE_MAX - buffer->length - 1) {
        return false;
    }
    size_t needed = buffer->length + extra + 1;
    if (needed <= buffer->capacity) {
        return true;
    }
    size_t capacity = buffer->capacity != 0 ? buffer->capacity : 256;
    while (capacity < needed) {
        if (capacity > SIZE_MAX / 2) {
            capacity = needed;
            break;
        }
        capacity *= 2;
    }
    char *data = (char *)realloc(buffer->data, capacity);
    if (data == NULL) {
        return false;
    }
    buffer->data = data;
    buffer->capacity = capacity;
    return true;
}

static bool dyn_append(dynbuf_t *buffer, const void *data, size_t length)
{
    if (!dyn_reserve(buffer, length)) {
        return false;
    }
    if (length > 0) {
        memcpy(buffer->data + buffer->length, data, length);
    }
    buffer->length += length;
    buffer->data[buffer->length] = '\0';
    return true;
}

static bool dyn_append_str(dynbuf_t *buffer, const char *text)
{
    return dyn_append(buffer, text, strlen(text));
}

static bool dyn_append_fmt(dynbuf_t *buffer, const char *format, ...)
{
    va_list arguments;
    va_list copy;
    va_start(arguments, format);
    va_copy(copy, arguments);
    int required = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    if (required < 0) {
        va_end(copy);
        return false;
    }
    bool ok = dyn_reserve(buffer, (size_t)required);
    if (ok) {
        vsnprintf(buffer->data + buffer->length, (size_t)required + 1, format, copy);
        buffer->length += (size_t)required;
    }
    va_end(copy);
    return ok;
}

static bool pdf_page_begin(pdf_page_t *page)
{
    page->content.length = 0;
    if (page->content.data != NULL) {
        page->content.data[0] = '\0';
    }
    page->lines = 0;
    return dyn_append_str(&page->content, "BT\n/F1 10 Tf\n40 802 Td\n");
}

static bool pdf_page_finish(pdf_page_t *page)
{
    return dyn_append_str(&page->content, "ET\n");
}

static bool pdf_add_line(pdf_page_t *page, const char *line, size_t length)
{
    dynbuf_t *content = &page->content;
    if (!dyn_append_str(content, "(")) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        char c = line[i];
        if (c == '\\' || c == '(' || c == ')') {
            if (!dyn_append(content, "\\", 1)) {
                return false;
            }
        }
        if (!dyn_append(content, &c, 1)) {
            return false;
        }
    }
    if (!dyn_append_str(content, ") Tj\n0 -14 Td\n")) {
        return false;
    }
    page->lines++;
    return true;
}

static bool pdf_start_page(pdf_page_t *pages, int *page_count, int *current)
{
    if (!pdf_page_finish(&pages[*current])) {
        return false;
    }
    if (*current + 1 >= PRINT_MAX_PAGES) {
        return false;
    }
    (*current)++;
    *page_count = *current + 1;
    return pdf_page_begin(&pages[*current]);
}

static bool pdf_flush_line(pdf_page_t *pages, int *page_count, int *current,
                           const char *line, size_t length)
{
    if (pages[*current].lines >= PRINT_LINES_PER_PAGE) {
        if (!pdf_start_page(pages, page_count, current)) {
            return false;
        }
    }
    return pdf_add_line(&pages[*current], line, length);
}

static bool build_pdf_from_text(const char *text, size_t text_length, uint8_t **output,
                                size_t *output_length)
{
    pdf_page_t pages[PRINT_MAX_PAGES];
    memset(pages, 0, sizeof(pages));
    int page_count = 1;
    int current = 0;
    if (!pdf_page_begin(&pages[0])) {
        return false;
    }

    char line[PRINT_MAX_COLUMNS + 1];
    size_t line_length = 0;
    bool line_emitted = false;
    bool ok = true;

    for (size_t index = 0; index < text_length && ok; ++index) {
        unsigned char c = (unsigned char)text[index];
        if (c == '\r') {
            continue;
        }
        if (c == '\n' || c == '\f') {
            if (line_length > 0 || !line_emitted) {
                if (!pdf_flush_line(pages, &page_count, &current, line, line_length)) {
                    ok = false;
                    break;
                }
            }
            line_length = 0;
            line_emitted = false;
            if (c == '\f') {
                if (!pdf_start_page(pages, &page_count, &current)) {
                    ok = false;
                    break;
                }
            }
            continue;
        }
        char printable = (c >= 32 && c <= 126) ? (char)c : '?';
        int repeat = c == '\t' ? 4 : 1;
        for (int i = 0; i < repeat && ok; ++i) {
            if (line_length >= PRINT_MAX_COLUMNS) {
                if (!pdf_flush_line(pages, &page_count, &current, line, line_length)) {
                    ok = false;
                    break;
                }
                line_length = 0;
                line_emitted = true;
            }
            line[line_length++] = c == '\t' ? ' ' : printable;
        }
    }
    if (ok && line_length > 0) {
        ok = pdf_flush_line(pages, &page_count, &current, line, line_length);
    }
    if (ok) {
        ok = pdf_page_finish(&pages[current]);
    }
    while (ok && page_count > 1 && pages[page_count - 1].lines == 0) {
        dyn_free(&pages[page_count - 1].content);
        page_count--;
    }
    if (!ok) {
        for (int i = 0; i < page_count; ++i) {
            dyn_free(&pages[i].content);
        }
        return false;
    }

    dynbuf_t file = {0};
    const int first_page_object = 4;
    int object_count = 3 + 2 * page_count;
    size_t *offsets = (size_t *)calloc((size_t)object_count + 1, sizeof(size_t));
    if (offsets == NULL) {
        for (int i = 0; i < page_count; ++i) {
            dyn_free(&pages[i].content);
        }
        return false;
    }

    static const char header[] = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";
    ok = dyn_append(&file, header, sizeof(header) - 1);

    offsets[1] = file.length;
    ok = ok && dyn_append_str(&file, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");

    offsets[2] = file.length;
    ok = ok && dyn_append_str(&file, "2 0 obj\n<< /Type /Pages /Kids [");
    for (int i = 0; ok && i < page_count; ++i) {
        ok = dyn_append_fmt(&file, "%d 0 R ", first_page_object + 2 * i);
    }
    ok = ok && dyn_append_fmt(&file, "] /Count %d >>\nendobj\n", page_count);

    offsets[3] = file.length;
    ok = ok && dyn_append_str(
                   &file,
                   "3 0 obj\n<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>\nendobj\n");

    for (int i = 0; ok && i < page_count; ++i) {
        int page_object = first_page_object + 2 * i;
        int content_object = page_object + 1;
        offsets[page_object] = file.length;
        ok = dyn_append_fmt(
            &file,
            "%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] "
            "/Resources << /Font << /F1 3 0 R >> >> /Contents %d 0 R >>\nendobj\n",
            page_object, content_object);
        offsets[content_object] = file.length;
        ok = ok && dyn_append_fmt(&file, "%d 0 obj\n<< /Length %lu >>\nstream\n",
                                  content_object,
                                  (unsigned long)pages[i].content.length);
        if (ok) {
            ok = dyn_append(&file, pages[i].content.data, pages[i].content.length);
        }
        ok = ok && dyn_append_str(&file, "endstream\nendobj\n");
    }

    size_t xref_offset = file.length;
    if (ok) {
        ok = dyn_append_fmt(&file, "xref\n0 %d\n", object_count + 1) &&
             dyn_append_str(&file, "0000000000 65535 f\r\n");
    }
    for (int i = 1; ok && i <= object_count; ++i) {
        ok = dyn_append_fmt(&file, "%010lu 00000 n\r\n", (unsigned long)offsets[i]);
    }
    if (ok) {
        ok = dyn_append_fmt(&file, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%lu\n%%%%EOF\n",
                            object_count + 1, (unsigned long)xref_offset);
    }

    for (int i = 0; i < page_count; ++i) {
        dyn_free(&pages[i].content);
    }
    free(offsets);
    if (!ok) {
        dyn_free(&file);
        return false;
    }
    *output = (uint8_t *)file.data;
    *output_length = file.length;
    return true;
}

static bool parse_printer_address(const char *address, printer_target_t *target)
{
    if (address == NULL || address[0] == '\0') {
        return false;
    }
    const char *cursor = address;
    if (strncasecmp(cursor, "ipp://", 6) == 0) {
        cursor += 6;
    } else if (strncasecmp(cursor, "http://", 7) == 0) {
        cursor += 7;
    } else if (strncasecmp(cursor, "https://", 8) == 0) {
        return false;
    }
    const char *slash = strchr(cursor, '/');
    const char *host_end = slash != NULL ? slash : cursor + strlen(cursor);
    const char *colon = (const char *)memchr(cursor, ':', (size_t)(host_end - cursor));
    size_t host_length = (size_t)((colon != NULL ? colon : host_end) - cursor);
    if (host_length == 0 || host_length >= sizeof(target->host)) {
        return false;
    }
    memcpy(target->host, cursor, host_length);
    target->host[host_length] = '\0';
    uint32_t port = 631;
    if (colon != NULL) {
        const char *port_text = colon + 1;
        if (port_text == host_end) {
            return false;
        }
        port = 0;
        for (const char *p = port_text; p < host_end; ++p) {
            if (*p < '0' || *p > '9') {
                return false;
            }
            port = port * 10u + (uint32_t)(*p - '0');
            if (port > 65535) {
                return false;
            }
        }
    }
    target->port = (uint16_t)port;
    const char *path = slash != NULL ? slash : "/ipp/print";
    if (path[0] != '/') {
        return false;
    }
    size_t path_length = strlen(path);
    if (path_length >= sizeof(target->path)) {
        return false;
    }
    memcpy(target->path, path, path_length + 1);
    return true;
}

bool print_service_validate_address(const char *address)
{
    printer_target_t target;
    return parse_printer_address(address, &target);
}

static size_t ipp_write_u16(uint8_t *buffer, uint16_t value)
{
    buffer[0] = (uint8_t)(value >> 8);
    buffer[1] = (uint8_t)(value & 0xff);
    return 2;
}

static bool ipp_add_attribute(uint8_t *buffer, size_t capacity, size_t *position,
                               uint8_t tag, const char *name, const char *value)
{
    size_t name_length = strlen(name);
    size_t value_length = strlen(value);
    if (name_length > 65535 || value_length > 65535) {
        return false;
    }
    size_t needed = 1 + 2 + name_length + 2 + value_length;
    if (*position + needed > capacity) {
        return false;
    }
    buffer[(*position)++] = tag;
    *position += ipp_write_u16(buffer + *position, (uint16_t)name_length);
    memcpy(buffer + *position, name, name_length);
    *position += name_length;
    *position += ipp_write_u16(buffer + *position, (uint16_t)value_length);
    memcpy(buffer + *position, value, value_length);
    *position += value_length;
    return true;
}

static bool ipp_build_attributes(uint8_t *buffer, size_t capacity, size_t *length,
                                 const char *printer_uri, const char *document_format,
                                 const char *job_name)
{
    if (capacity < 12) {
        return false;
    }
    buffer[0] = 0x01;
    buffer[1] = 0x01;
    size_t position = 2;
    position += ipp_write_u16(buffer + position, 0x0002);
    position += ipp_write_u16(buffer + position, 0x0000);
    position += ipp_write_u16(buffer + position, 0x0001);
    buffer[position++] = 0x01;
    if (!ipp_add_attribute(buffer, capacity, &position, 0x47, "attributes-charset", "utf-8") ||
        !ipp_add_attribute(buffer, capacity, &position, 0x48,
                           "attributes-natural-language", "en") ||
        !ipp_add_attribute(buffer, capacity, &position, 0x45, "printer-uri", printer_uri) ||
        !ipp_add_attribute(buffer, capacity, &position, 0x42, "requesting-user-name", "tab5") ||
        !ipp_add_attribute(buffer, capacity, &position, 0x42, "job-name", job_name) ||
        !ipp_add_attribute(buffer, capacity, &position, 0x49, "document-format",
                           document_format)) {
        return false;
    }
    if (position >= capacity) {
        return false;
    }
    buffer[position++] = 0x03;
    *length = position;
    return true;
}

static bool ipp_response_ok(const uint8_t *response, size_t length, uint16_t *status)
{
    if (response == NULL || length < 8) {
        return false;
    }
    *status = (uint16_t)((response[2] << 8) | response[3]);
    return *status < 0x0100;
}

static bool read_text_file(const char *path, char **text, size_t *length)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        set_status("Could not open the text file");
        return false;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        set_status("Could not read the text file");
        return false;
    }
    long size = ftell(file);
    if (size < 0 || (size_t)size > PRINT_MAX_TEXT) {
        fclose(file);
        set_status("Text file is too large");
        return false;
    }
    if (fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        set_status("Could not read the text file");
        return false;
    }
    char *buffer = (char *)malloc((size_t)size + 1);
    if (buffer == NULL) {
        fclose(file);
        set_status("Not enough memory for the text file");
        return false;
    }
    size_t read = fread(buffer, 1, (size_t)size, file);
    fclose(file);
    if (read != (size_t)size) {
        free(buffer);
        set_status("Could not read the text file");
        return false;
    }
    buffer[size] = '\0';
    *text = buffer;
    *length = (size_t)size;
    return true;
}

static const char *file_extension(const char *path)
{
    const char *dot = strrchr(path, '.');
    return dot != NULL ? dot : "";
}

static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static bool prepare_print_body(const print_job_t *job, uint8_t **body, size_t *body_length)
{
    const char *format = NULL;
    char target_name[128];
    uint8_t *document = NULL;
    size_t document_length = 0;
    bool document_owned = true;
    FILE *file = NULL;
    bool direct_file = false;

    if (job->test_page) {
        static const char test_text[] =
            "M5Stack Tab5 print test\n"
            "=======================\n\n"
            "Printing from the Tab5 Print app.\n"
            "The printer accepts IPP jobs with PDF or JPEG documents.\n";
        if (!build_pdf_from_text(test_text, sizeof(test_text) - 1, &document,
                                 &document_length)) {
            set_status("Could not build the test page");
            return false;
        }
        format = "application/pdf";
        snprintf(target_name, sizeof(target_name), "Tab5 test page");
    } else {
        const char *extension = file_extension(job->file_path);
        const char *name = base_name(job->file_path);
        size_t name_length = strlen(name);
        if (name_length >= sizeof(target_name)) {
            name_length = sizeof(target_name) - 1;
        }
        memcpy(target_name, name, name_length);
        target_name[name_length] = '\0';
        if (strcasecmp(extension, ".jpg") == 0 || strcasecmp(extension, ".jpeg") == 0) {
            format = "image/jpeg";
        } else if (strcasecmp(extension, ".pdf") == 0) {
            format = "application/pdf";
        } else if (strcasecmp(extension, ".txt") == 0) {
            char *text = NULL;
            size_t text_length = 0;
            if (!read_text_file(job->file_path, &text, &text_length)) {
                return false;
            }
            bool ok = build_pdf_from_text(text, text_length, &document, &document_length);
            free(text);
            if (!ok) {
                set_status("Could not build the PDF document");
                return false;
            }
            format = "application/pdf";
        } else {
            set_status("Unsupported document type");
            return false;
        }
        if (format != NULL && document == NULL) {
            file = fopen(job->file_path, "rb");
            if (file == NULL) {
                set_status("Could not open the document");
                return false;
            }
            if (fseek(file, 0, SEEK_END) != 0) {
                fclose(file);
                set_status("Could not read the document");
                return false;
            }
            long size = ftell(file);
            if (size <= 0 || (size_t)size > PRINT_MAX_DOCUMENT) {
                fclose(file);
                set_status("Document is too large");
                return false;
            }
            document_length = (size_t)size;
            direct_file = true;
        }
    }

    char printer_uri[512];
    if (job->usb) {
        snprintf(printer_uri, sizeof(printer_uri), "ipp://localhost/ipp/print");
    } else {
        printer_target_t target;
        if (!parse_printer_address(job->address, &target)) {
            set_status("Invalid printer address");
            free(document);
            return false;
        }
        snprintf(printer_uri, sizeof(printer_uri), "ipp://%s:%u%s", target.host,
                 (unsigned)target.port, target.path);
    }

    uint8_t attributes[PRINT_IPP_ATTRIBUTES_MAX];
    size_t attribute_length = 0;
    if (!ipp_build_attributes(attributes, sizeof(attributes), &attribute_length,
                              printer_uri, format, target_name)) {
        set_status("Printer address is too long");
        free(document);
        if (file != NULL) {
            fclose(file);
        }
        return false;
    }
    if ((size_t)attribute_length + document_length > PRINT_MAX_DOCUMENT) {
        set_status("Document is too large");
        free(document);
        if (file != NULL) {
            fclose(file);
        }
        return false;
    }

    uint8_t *total = (uint8_t *)malloc((size_t)attribute_length + document_length);
    if (total == NULL) {
        set_status("Not enough memory for the print job");
        free(document);
        if (file != NULL) {
            fclose(file);
        }
        return false;
    }
    memcpy(total, attributes, attribute_length);
    bool ok = true;
    if (direct_file) {
        if (fseek(file, 0, SEEK_SET) != 0) {
            ok = false;
        }
        if (ok) {
            size_t read = fread(total + attribute_length, 1, document_length, file);
            ok = read == document_length;
        }
        fclose(file);
        if (!ok) {
            set_status("Could not read the document");
        }
    } else {
        memcpy(total + attribute_length, document, document_length);
    }
    if (!ok) {
        free(total);
        free(document);
        return false;
    }
    if (document_owned) {
        free(document);
    }
    *body = total;
    *body_length = (size_t)attribute_length + document_length;
    return true;
}

static void build_error(char *buffer, size_t capacity, const char *prefix, int error)
{
    snprintf(buffer, capacity, "%s (HTTP %d)", prefix, error);
}

static bool send_http_print(const print_job_t *job, const uint8_t *body, size_t body_length,
                            char *error, size_t error_capacity)
{
    printer_target_t target;
    if (!parse_printer_address(job->address, &target)) {
        snprintf(error, error_capacity, "Invalid printer address");
        return false;
    }
    char url[512];
    int url_length = snprintf(url, sizeof(url), "http://%s:%u%s", target.host,
                              (unsigned)target.port, target.path);
    if (url_length <= 0 || url_length >= (int)sizeof(url) ||
        body_length > (size_t)INT32_MAX) {
        snprintf(error, error_capacity, "Printer address or document is too large");
        return false;
    }
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 45000,
        .buffer_size = 2048,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        snprintf(error, error_capacity, "Could not initialize the HTTP client");
        return false;
    }
    esp_http_client_set_header(client, "Content-Type", "application/ipp");
    esp_http_client_set_header(client, "Connection", "close");
    bool ok = esp_http_client_open(client, (int)body_length) == ESP_OK;
    if (ok) {
        size_t sent = 0;
        while (sent < body_length) {
            int chunk = (int)((body_length - sent) > 4096 ? 4096 : (body_length - sent));
            int written = esp_http_client_write(client, (const char *)body + sent, chunk);
            if (written <= 0) {
                ok = false;
                break;
            }
            sent += (size_t)written;
        }
    }
    int64_t content_length = -1;
    int http_status = 0;
    if (ok) {
        content_length = esp_http_client_fetch_headers(client);
        http_status = esp_http_client_get_status_code(client);
        if (content_length < 0 || http_status != 200) {
            ok = false;
        }
    }
    uint8_t response[4096];
    size_t response_length = 0;
    if (ok) {
        int read = esp_http_client_read_response(client, (char *)response, sizeof(response));
        if (read > 0) {
            response_length = (size_t)read;
        }
        int extra = 0;
        while (response_length < 8 && (extra = esp_http_client_read_response(
                                              client, (char *)response + response_length,
                                              (int)(sizeof(response) - response_length))) > 0) {
            response_length += (size_t)extra;
        }
        if (response_length < 8) {
            ok = false;
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (!ok) {
        if (http_status != 0) {
            build_error(error, error_capacity, "Printer returned", http_status);
        } else {
            snprintf(error, error_capacity, "Could not communicate with the printer");
        }
        return false;
    }
    uint16_t ipp_status = 0;
    if (!ipp_response_ok(response, response_length, &ipp_status)) {
        snprintf(error, error_capacity, "Printer rejected the job (IPP 0x%04x)", ipp_status);
        return false;
    }
    (void)content_length;
    return true;
}

static bool send_usb_print(const uint8_t *body, size_t body_length, char *error,
                           size_t error_capacity)
{
    if (!usb_printer_is_ready()) {
        char usb_status[128];
        usb_printer_get_status(usb_status, sizeof(usb_status));
        snprintf(error, error_capacity, "%s", usb_status);
        return false;
    }
    uint8_t response[4096];
    size_t response_length = 0;
    int http_status = 0;
    if (!usb_printer_post(body, body_length, response, sizeof(response), &response_length,
                          &http_status)) {
        if (http_status != 0) {
            build_error(error, error_capacity, "USB printer returned", http_status);
        } else {
            char usb_status[128];
            usb_printer_get_status(usb_status, sizeof(usb_status));
            snprintf(error, error_capacity, "%s", usb_status[0] ? usb_status
                                                                 : "USB printer transfer failed");
        }
        return false;
    }
    uint16_t ipp_status = 0;
    if (!ipp_response_ok(response, response_length, &ipp_status)) {
        snprintf(error, error_capacity, "USB printer rejected the job (IPP 0x%04x)",
                 ipp_status);
        return false;
    }
    return true;
}

static void print_worker(void *arg)
{
    (void)arg;
    for (;;) {
        print_job_t job;
        if (xQueueReceive(s_queue, &job, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        s_busy = true;
        s_state = PRINT_STATE_BUSY;
        set_status("Preparing the print job...");
        uint8_t *body = NULL;
        size_t body_length = 0;
        bool ok = prepare_print_body(&job, &body, &body_length);
        char error[PRINT_STATUS_MAX] = "Printing failed";
        if (ok) {
            set_status("Sending the print job...");
            if (job.usb) {
                ok = send_usb_print(body, body_length, error, sizeof(error));
            } else {
                ok = send_http_print(&job, body, body_length, error, sizeof(error));
            }
        } else {
            snprintf(error, sizeof(error), "%s", "Could not prepare the document");
        }
        free(body);
        if (ok) {
            s_state = PRINT_STATE_SUCCESS;
            set_status(job.usb ? "Print job sent to the USB printer"
                               : "Print job sent to the network printer");
        } else {
            s_state = PRINT_STATE_ERROR;
            set_status(error);
            ESP_LOGW(TAG, "Print job failed: %s", error);
        }
        s_busy = false;
    }
}

static bool queue_job(const print_job_t *job)
{
    if (!print_service_init() || s_queue == NULL || s_busy) {
        return false;
    }
    s_busy = true;
    s_state = PRINT_STATE_BUSY;
    set_status("Print job queued");
    if (xQueueSend(s_queue, job, 0) != pdTRUE) {
        s_busy = false;
        s_state = PRINT_STATE_ERROR;
        set_status("The print queue is full");
        return false;
    }
    return true;
}

bool print_service_init(void)
{
    if (s_queue != NULL) {
        return true;
    }
    s_status_lock = xSemaphoreCreateMutex();
    s_queue = xQueueCreate(PRINT_QUEUE_LENGTH, sizeof(print_job_t));
    if (s_status_lock == NULL || s_queue == NULL) {
        if (s_queue != NULL) {
            vQueueDelete(s_queue);
            s_queue = NULL;
        }
        if (s_status_lock != NULL) {
            vSemaphoreDelete(s_status_lock);
            s_status_lock = NULL;
        }
        return false;
    }
    BaseType_t created = xTaskCreateWithCaps(print_worker, "print_service", PRINT_TASK_STACK,
                                             NULL, 5, &s_task,
                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (created != pdPASS) {
        created = xTaskCreate(print_worker, "print_service", PRINT_TASK_STACK, NULL, 5,
                              &s_task);
    }
    if (created != pdPASS) {
        s_task = NULL;
        vQueueDelete(s_queue);
        s_queue = NULL;
        return false;
    }
    set_status("Ready");
    return true;
}

bool print_service_print_network(const char *address, const char *file_path, bool test_page)
{
    if (address == NULL || address[0] == '\0' || strlen(address) >= PRINT_ADDRESS_MAX) {
        return false;
    }
    if (!test_page && (file_path == NULL || file_path[0] == '\0' ||
                       strlen(file_path) >= PRINT_PATH_MAX)) {
        return false;
    }
    printer_target_t target;
    if (!parse_printer_address(address, &target)) {
        return false;
    }
    print_job_t job = {0};
    job.test_page = test_page;
    snprintf(job.address, sizeof(job.address), "%s", address);
    if (!test_page) {
        snprintf(job.file_path, sizeof(job.file_path), "%s", file_path);
    }
    return queue_job(&job);
}

bool print_service_print_usb(const char *file_path, bool test_page)
{
    if (!test_page && (file_path == NULL || file_path[0] == '\0' ||
                       strlen(file_path) >= PRINT_PATH_MAX)) {
        return false;
    }
    print_job_t job = {0};
    job.usb = true;
    job.test_page = test_page;
    if (!test_page) {
        snprintf(job.file_path, sizeof(job.file_path), "%s", file_path);
    }
    return queue_job(&job);
}
