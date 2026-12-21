#include "usb_printer.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb/usb_host.h"
#include "usb/usb_types_ch9.h"

#define USB_PRINTER_TRANSFER_SIZE 2048
#define USB_PRINTER_RAW_SIZE 65536
#define USB_PRINTER_TASK_STACK 8192
#define USB_PRINTER_EVENT_QUEUE 4

static const char *TAG = "usb_printer";

static usb_host_client_handle_t s_client;
static TaskHandle_t s_task;
static SemaphoreHandle_t s_gate;
static SemaphoreHandle_t s_done;
static SemaphoreHandle_t s_status_lock;
static QueueHandle_t s_arrivals;
static usb_device_handle_t s_device;
static usb_transfer_t *s_transfer;
static uint8_t s_interface;
static bool s_interface_claimed;
static uint8_t s_ep_in;
static uint8_t s_ep_out;
static uint16_t s_mps_in;
static volatile bool s_ready;
static volatile bool s_gone;
static volatile bool s_poisoned;
static char s_status[128];
static uint8_t *s_raw;

static void set_status(const char *text)
{
    if (s_status_lock == NULL) {
        return;
    }
    xSemaphoreTake(s_status_lock, portMAX_DELAY);
    snprintf(s_status, sizeof(s_status), "%s", text);
    xSemaphoreGive(s_status_lock);
}

void usb_printer_get_status(char *buffer, size_t capacity)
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

bool usb_printer_is_ready(void)
{
    return s_ready;
}

static void transfer_done(usb_transfer_t *transfer)
{
    (void)transfer;
    if (s_done != NULL) {
        xSemaphoreGive(s_done);
    }
}

static bool find_printer_interface(const usb_config_desc_t *config, uint8_t *interface_number,
                                   uint8_t *alternate, uint8_t *ep_in, uint8_t *ep_out,
                                   uint16_t *mps_in)
{
    const uint8_t *data = (const uint8_t *)config;
    size_t total = config->wTotalLength;
    if (total < 9 || total > 4096) {
        return false;
    }
    bool candidate = false;
    bool found_in = false;
    bool found_out = false;
    uint8_t found_interface = 0;
    uint8_t found_alternate = 0;
    uint16_t found_mps = 0;
    size_t offset = 0;
    while (offset + 2 <= total) {
        uint8_t length = data[offset];
        uint8_t type = data[offset + 1];
        if (length < 2 || offset + length > total) {
            return false;
        }
        if (type == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
            if (candidate && found_in && found_out) {
                break;
            }
            const usb_intf_desc_t *descriptor =
                (const usb_intf_desc_t *)(data + offset);
            if (descriptor->bInterfaceClass == USB_CLASS_PRINTER &&
                descriptor->bInterfaceSubClass == 1 &&
                descriptor->bInterfaceProtocol == 4) {
                candidate = true;
                found_interface = descriptor->bInterfaceNumber;
                found_alternate = descriptor->bAlternateSetting;
                found_in = false;
                found_out = false;
                found_mps = 0;
            } else if (candidate) {
                break;
            }
        } else if (type == USB_B_DESCRIPTOR_TYPE_ENDPOINT && candidate) {
            const usb_ep_desc_t *endpoint = (const usb_ep_desc_t *)(data + offset);
            if ((endpoint->bmAttributes & USB_BM_ATTRIBUTES_XFERTYPE_MASK) ==
                USB_BM_ATTRIBUTES_XFER_BULK) {
                if (endpoint->bEndpointAddress & 0x80) {
                    if (!found_in) {
                        *ep_in = endpoint->bEndpointAddress;
                        found_mps = endpoint->wMaxPacketSize &
                                    USB_W_MAX_PACKET_SIZE_MPS_MASK;
                        found_in = true;
                    }
                } else if (!found_out) {
                    *ep_out = endpoint->bEndpointAddress;
                    found_out = true;
                }
            }
        }
        offset += length;
    }
    if (!candidate || !found_in || !found_out || found_mps == 0) {
        return false;
    }
    *interface_number = found_interface;
    *alternate = found_alternate;
    *mps_in = found_mps;
    return true;
}

static void detach_device(void)
{
    s_ready = false;
    if (s_transfer != NULL) {
        usb_host_transfer_free(s_transfer);
        s_transfer = NULL;
    }
    if (s_device != NULL) {
        if (s_interface_claimed) {
            usb_host_interface_release(s_client, s_device, s_interface);
            s_interface_claimed = false;
        }
        usb_host_device_close(s_client, s_device);
        s_device = NULL;
    }
    s_ep_in = 0;
    s_ep_out = 0;
    s_mps_in = 0;
    s_gone = false;
    s_poisoned = false;
}

static bool attach_device(uint8_t address)
{
    usb_device_handle_t device = NULL;
    if (usb_host_device_open(s_client, address, &device) != ESP_OK) {
        return false;
    }
    const usb_config_desc_t *config = NULL;
    if (usb_host_get_active_config_descriptor(device, &config) != ESP_OK ||
        config == NULL) {
        usb_host_device_close(s_client, device);
        return false;
    }
    uint8_t interface = 0;
    uint8_t alternate = 0;
    uint8_t ep_in = 0;
    uint8_t ep_out = 0;
    uint16_t mps_in = 0;
    if (!find_printer_interface(config, &interface, &alternate, &ep_in, &ep_out, &mps_in)) {
        usb_host_device_close(s_client, device);
        return false;
    }
    usb_transfer_t *transfer = NULL;
    if (usb_host_transfer_alloc(USB_PRINTER_TRANSFER_SIZE, 0, &transfer) != ESP_OK ||
        transfer == NULL) {
        usb_host_device_close(s_client, device);
        set_status("USB printer: out of memory");
        return false;
    }
    if (usb_host_interface_claim(s_client, device, interface, alternate) != ESP_OK) {
        usb_host_transfer_free(transfer);
        usb_host_device_close(s_client, device);
        set_status("USB printer interface is unavailable");
        return false;
    }
    s_device = device;
    s_transfer = transfer;
    s_interface = interface;
    s_interface_claimed = true;
    s_ep_in = ep_in;
    s_ep_out = ep_out;
    s_mps_in = mps_in;
    s_gone = false;
    s_poisoned = false;
    s_ready = true;
    set_status("USB IPP printer ready");
    ESP_LOGI(TAG, "USB IPP printer ready (interface %u)", interface);
    return true;
}

static void client_event(const usb_host_client_event_msg_t *event, void *arg)
{
    (void)arg;
    if (event->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        uint8_t address = event->new_dev.address;
        if (s_arrivals != NULL) {
            xQueueSend(s_arrivals, &address, 0);
        }
    } else if (event->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        if (s_device != NULL && event->dev_gone.dev_hdl == s_device) {
            s_gone = true;
        }
    }
}

static void usb_printer_task(void *arg)
{
    (void)arg;
    for (;;) {
        usb_host_client_handle_events(s_client, pdMS_TO_TICKS(50));
        if (xSemaphoreTake(s_gate, 0) != pdTRUE) {
            continue;
        }
        if (s_device != NULL && (s_gone || s_poisoned)) {
            bool poisoned = s_poisoned;
            detach_device();
            set_status(poisoned ? "USB printer error; reconnect it"
                                : "USB printer disconnected");
        }
        if (s_device == NULL) {
            uint8_t address;
            while (xQueueReceive(s_arrivals, &address, 0) == pdTRUE) {
                if (s_device == NULL && !attach_device(address)) {
                    set_status("No compatible USB printer");
                }
            }
        } else {
            uint8_t address;
            while (xQueueReceive(s_arrivals, &address, 0) == pdTRUE) {
                /* Only one USB printer is supported. */
            }
        }
        xSemaphoreGive(s_gate);
    }
}

bool usb_printer_init(void)
{
    if (s_client != NULL) {
        return true;
    }
    s_gate = xSemaphoreCreateMutex();
    s_done = xSemaphoreCreateBinary();
    s_status_lock = xSemaphoreCreateMutex();
    s_arrivals = xQueueCreate(USB_PRINTER_EVENT_QUEUE, sizeof(uint8_t));
    s_raw = (uint8_t *)heap_caps_malloc(USB_PRINTER_RAW_SIZE,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_gate == NULL || s_done == NULL || s_status_lock == NULL || s_arrivals == NULL ||
        s_raw == NULL) {
        set_status("USB printer: out of memory");
        return false;
    }
    usb_host_client_config_t config = {
        .is_synchronous = false,
        .max_num_event_msg = 5,
        .async = {
            .client_event_callback = client_event,
            .callback_arg = NULL,
        },
    };
    if (usb_host_client_register(&config, &s_client) != ESP_OK) {
        s_client = NULL;
        set_status("USB printing is unavailable");
        ESP_LOGE(TAG, "Could not register the USB host client");
        return false;
    }
    BaseType_t created = xTaskCreateWithCaps(usb_printer_task, "usb_printer",
                                             USB_PRINTER_TASK_STACK, NULL, 4, &s_task,
                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (created != pdPASS) {
        created = xTaskCreate(usb_printer_task, "usb_printer", USB_PRINTER_TASK_STACK,
                              NULL, 4, &s_task);
    }
    if (created != pdPASS) {
        usb_host_client_deregister(s_client);
        s_client = NULL;
        s_task = NULL;
        set_status("USB printer: out of memory");
        return false;
    }
    set_status("No compatible USB printer");
    return true;
}

static bool usb_send(const uint8_t *data, size_t length)
{
    if (s_device == NULL || s_transfer == NULL || s_ep_out == 0) {
        return false;
    }
    while (length > 0) {
        size_t chunk = length < USB_PRINTER_TRANSFER_SIZE ? length : USB_PRINTER_TRANSFER_SIZE;
        memcpy(s_transfer->data_buffer, data, chunk);
        xSemaphoreTake(s_done, 0);
        s_transfer->device_handle = s_device;
        s_transfer->bEndpointAddress = s_ep_out;
        s_transfer->num_bytes = (int)chunk;
        s_transfer->callback = transfer_done;
        s_transfer->context = NULL;
        if (usb_host_transfer_submit(s_transfer) != ESP_OK) {
            s_poisoned = true;
            return false;
        }
        if (xSemaphoreTake(s_done, pdMS_TO_TICKS(10000)) != pdTRUE) {
            usb_host_endpoint_halt(s_device, s_ep_out);
            usb_host_endpoint_flush(s_device, s_ep_out);
            usb_host_endpoint_clear(s_device, s_ep_out);
            xSemaphoreTake(s_done, portMAX_DELAY);
            s_poisoned = true;
            return false;
        }
        if (s_transfer->status != USB_TRANSFER_STATUS_COMPLETED ||
            s_transfer->actual_num_bytes != (int)chunk) {
            s_poisoned = true;
            return false;
        }
        data += chunk;
        length -= chunk;
    }
    return true;
}

static int usb_receive(uint8_t *buffer, size_t capacity)
{
    if (s_device == NULL || s_transfer == NULL || s_ep_in == 0) {
        return -1;
    }
    size_t size = capacity < USB_PRINTER_TRANSFER_SIZE ? capacity : USB_PRINTER_TRANSFER_SIZE;
    uint16_t mps = s_mps_in > 0 ? s_mps_in : 64;
    size -= size % mps;
    if (size < mps) {
        return -1;
    }
    if (size > USB_PRINTER_TRANSFER_SIZE) {
        size = USB_PRINTER_TRANSFER_SIZE;
    }
    xSemaphoreTake(s_done, 0);
    s_transfer->device_handle = s_device;
    s_transfer->bEndpointAddress = s_ep_in;
    s_transfer->num_bytes = (int)size;
    s_transfer->callback = transfer_done;
    s_transfer->context = NULL;
    if (usb_host_transfer_submit(s_transfer) != ESP_OK) {
        s_poisoned = true;
        return -1;
    }
    if (xSemaphoreTake(s_done, pdMS_TO_TICKS(30000)) != pdTRUE) {
        usb_host_endpoint_halt(s_device, s_ep_in);
        usb_host_endpoint_flush(s_device, s_ep_in);
        usb_host_endpoint_clear(s_device, s_ep_in);
        xSemaphoreTake(s_done, portMAX_DELAY);
        s_poisoned = true;
        return -1;
    }
    if (s_transfer->status != USB_TRANSFER_STATUS_COMPLETED ||
        s_transfer->actual_num_bytes < 0 ||
        s_transfer->actual_num_bytes > (int)size) {
        s_poisoned = true;
        return -1;
    }
    memcpy(buffer, s_transfer->data_buffer, (size_t)s_transfer->actual_num_bytes);
    return s_transfer->actual_num_bytes;
}

static size_t find_crlf(const uint8_t *data, size_t length, size_t start)
{
    for (size_t i = start; i + 1 < length; ++i) {
        if (data[i] == '\r' && data[i + 1] == '\n') {
            return i;
        }
    }
    return SIZE_MAX;
}

static size_t find_header_end(const uint8_t *data, size_t length)
{
    for (size_t i = 0; i + 3 < length; ++i) {
        if (data[i] == '\r' && data[i + 1] == '\n' &&
            data[i + 2] == '\r' && data[i + 3] == '\n') {
            return i;
        }
    }
    return SIZE_MAX;
}

static bool header_name_is(const uint8_t *line, size_t line_length, const char *name)
{
    size_t name_length = strlen(name);
    return line_length >= name_length &&
           strncasecmp((const char *)line, name, name_length) == 0;
}

static bool parse_headers(const uint8_t *data, size_t header_end, int *status,
                          bool *chunked, size_t *content_length)
{
    size_t first_end = find_crlf(data, header_end, 0);
    if (first_end == SIZE_MAX || first_end < 12 ||
        memcmp(data, "HTTP/1.", 7) != 0) {
        return false;
    }
    if (data[7] != '0' && data[7] != '1') {
        return false;
    }
    const uint8_t *code = (const uint8_t *)memchr(data, ' ', first_end);
    if (code == NULL || (size_t)(code - data) + 3 > first_end ||
        code[1] < '0' || code[1] > '9' || code[2] < '0' || code[2] > '9' ||
        code[3] < '0' || code[3] > '9') {
        return false;
    }
    *status = (code[1] - '0') * 100 + (code[2] - '0') * 10 + (code[3] - '0');
    *chunked = false;
    *content_length = 0;
    bool has_length = false;
    size_t position = first_end + 2;
    while (position < header_end) {
        size_t line_end = find_crlf(data, header_end, position);
        if (line_end == SIZE_MAX) {
            return false;
        }
        const uint8_t *line = data + position;
        size_t line_length = line_end - position;
        const uint8_t *colon = memchr(line, ':', line_length);
        if (colon != NULL) {
            size_t name_length = (size_t)(colon - line);
            const uint8_t *value = colon + 1;
            size_t value_length = line_length - name_length - 1;
            while (value_length > 0 && (*value == ' ' || *value == '\t')) {
                value++;
                value_length--;
            }
            while (value_length > 0 && (value[value_length - 1] == ' ' ||
                                        value[value_length - 1] == '\t')) {
                value_length--;
            }
            if (header_name_is(line, name_length, "Content-Length")) {
                if (has_length || value_length == 0 ||
                    value_length > 18) {
                    return false;
                }
                size_t parsed = 0;
                for (size_t i = 0; i < value_length; ++i) {
                    if (value[i] < '0' || value[i] > '9') {
                        return false;
                    }
                    parsed = parsed * 10u + (size_t)(value[i] - '0');
                }
                *content_length = parsed;
                has_length = true;
            } else if (header_name_is(line, name_length, "Transfer-Encoding")) {
                if (value_length >= 7 &&
                    strncasecmp((const char *)value, "chunked", 7) == 0) {
                    *chunked = true;
                }
            }
        }
        position = line_end + 2;
    }
    if (has_length && *chunked) {
        return false;
    }
    return true;
}

static int chunked_complete(const uint8_t *data, size_t length, size_t *decoded)
{
    size_t position = 0;
    size_t total = 0;
    for (;;) {
        size_t line_end = find_crlf(data, length, position);
        if (line_end == SIZE_MAX) {
            return 0;
        }
        size_t chunk_size = 0;
        size_t digits = 0;
        size_t i = position;
        for (; i < line_end && data[i] != ';'; ++i) {
            uint8_t c = data[i];
            unsigned value;
            if (c >= '0' && c <= '9') {
                value = c - '0';
            } else if (c >= 'a' && c <= 'f') {
                value = c - 'a' + 10;
            } else if (c >= 'A' && c <= 'F') {
                value = c - 'A' + 10;
            } else {
                return -1;
            }
            if (digits > 7 || chunk_size > (USB_PRINTER_RAW_SIZE - value) / 16) {
                return -1;
            }
            chunk_size = chunk_size * 16 + value;
            digits++;
        }
        if (digits == 0) {
            return -1;
        }
        position = line_end + 2;
        if (chunk_size == 0) {
            for (;;) {
                if (position + 2 > length) {
                    return 0;
                }
                if (data[position] == '\r' && data[position + 1] == '\n') {
                    *decoded = total;
                    return 1;
                }
                size_t trailer_end = find_crlf(data, length, position);
                if (trailer_end == SIZE_MAX) {
                    return 0;
                }
                position = trailer_end + 2;
            }
        }
        if (chunk_size > length - position || position + chunk_size + 2 > length) {
            return 0;
        }
        position += chunk_size;
        if (data[position] != '\r' || data[position + 1] != '\n') {
            return -1;
        }
        position += 2;
        total += chunk_size;
    }
}

static bool chunked_decode(const uint8_t *data, size_t length, uint8_t *output,
                           size_t capacity, size_t *output_length)
{
    size_t position = 0;
    size_t written = 0;
    for (;;) {
        size_t line_end = find_crlf(data, length, position);
        if (line_end == SIZE_MAX) {
            return false;
        }
        size_t chunk_size = 0;
        size_t digits = 0;
        for (size_t i = position; i < line_end && data[i] != ';'; ++i) {
            uint8_t c = data[i];
            unsigned value;
            if (c >= '0' && c <= '9') {
                value = c - '0';
            } else if (c >= 'a' && c <= 'f') {
                value = c - 'a' + 10;
            } else if (c >= 'A' && c <= 'F') {
                value = c - 'A' + 10;
            } else {
                return false;
            }
            chunk_size = chunk_size * 16 + value;
            digits++;
        }
        if (digits == 0) {
            return false;
        }
        position = line_end + 2;
        if (chunk_size == 0) {
            break;
        }
        if (position + chunk_size + 2 > length || written + chunk_size > capacity) {
            return false;
        }
        memcpy(output + written, data + position, chunk_size);
        written += chunk_size;
        position += chunk_size;
        if (data[position] != '\r' || data[position + 1] != '\n') {
            return false;
        }
        position += 2;
    }
    *output_length = written;
    return true;
}

bool usb_printer_post(const uint8_t *request, size_t request_length, uint8_t *response,
                      size_t response_capacity, size_t *response_length, int *http_status)
{
    if (s_gate == NULL || s_raw == NULL || !s_ready || s_gone || s_poisoned ||
        request == NULL || request_length == 0 || response == NULL ||
        response_capacity == 0 || response_length == NULL || http_status == NULL) {
        return false;
    }
    *response_length = 0;
    *http_status = 0;
    if (xSemaphoreTake(s_gate, pdMS_TO_TICKS(2000)) != pdTRUE) {
        set_status("USB printer is busy");
        return false;
    }
    char header[192];
    int header_length = snprintf(header, sizeof(header),
                                 "POST /ipp/print HTTP/1.1\r\n"
                                 "Host: localhost\r\n"
                                 "Content-Type: application/ipp\r\n"
                                 "Content-Length: %u\r\n"
                                 "Connection: close\r\n\r\n",
                                 (unsigned)request_length);
    bool ok = header_length > 0 && header_length < (int)sizeof(header) &&
              usb_send((const uint8_t *)header, (size_t)header_length) &&
              usb_send(request, request_length);
    if (!ok) {
        set_status("USB printer transfer failed");
        xSemaphoreGive(s_gate);
        return false;
    }

    size_t raw_length = 0;
    bool result = false;
    for (;;) {
        if (raw_length >= 4) {
            size_t header_end = find_header_end(s_raw, raw_length);
            if (header_end != SIZE_MAX) {
                int status = 0;
                bool chunked = false;
                size_t content_length = 0;
                if (!parse_headers(s_raw, header_end, &status, &chunked, &content_length)) {
                    set_status("USB printer returned an invalid response");
                    break;
                }
                if (status == 100) {
                    size_t remove_length = header_end + 4;
                    memmove(s_raw, s_raw + remove_length, raw_length - remove_length);
                    raw_length -= remove_length;
                    continue;
                }
                *http_status = status;
                if (status != 200) {
                    break;
                }
                if (chunked) {
                    size_t decoded = 0;
                    int complete = chunked_complete(s_raw + header_end + 4,
                                                    raw_length - header_end - 4, &decoded);
                    if (complete < 0) {
                        set_status("USB printer returned a malformed response");
                        break;
                    }
                    if (complete == 1) {
                        result = chunked_decode(s_raw + header_end + 4,
                                                raw_length - header_end - 4, response,
                                                response_capacity, response_length);
                        break;
                    }
                } else {
                    if (raw_length >= header_end + 4 + content_length) {
                        if (content_length > response_capacity) {
                            set_status("USB printer response is too large");
                            break;
                        }
                        memcpy(response, s_raw + header_end + 4, content_length);
                        *response_length = content_length;
                        result = true;
                        break;
                    }
                }
            }
        }
        if (raw_length >= USB_PRINTER_RAW_SIZE) {
            set_status("USB printer response is too large");
            break;
        }
        int received = usb_receive(s_raw + raw_length, USB_PRINTER_RAW_SIZE - raw_length);
        if (received <= 0) {
            set_status("USB printer transfer failed");
            break;
        }
        raw_length += (size_t)received;
    }
    xSemaphoreGive(s_gate);
    return result;
}
