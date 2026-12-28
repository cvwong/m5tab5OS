#include "share_service.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "storage.h"
#include "wifi_manager.h"

#define SHARE_PATH_MAX 512
#define SHARE_QUERY_MAX 1024
#define SHARE_USERNAME "tab5"
#define SHARE_PASSWORD_LEN 8
#define SHARE_AUTH_MAX 64

static const char *TAG = "share_service";
static httpd_handle_t s_server;

static const char s_password_alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
static char s_password[SHARE_PASSWORD_LEN + 1];
static char s_auth_b64[SHARE_AUTH_MAX];

static portMUX_TYPE s_event_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_upload_seq;
static uint32_t s_upload_seen;
static char s_upload_name[SHARE_SERVICE_UPLOAD_NAME_MAX];

static const char INDEX_HTML[] = R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<link rel="icon" href="data:,">
<title>Tab5 file sharing</title>
<style>
:root { color-scheme: dark; --bg:#0b0f14; --panel:#151b23; --panel2:#1c2530; --border:#293442; --text:#f2f5f8; --muted:#8b97a8; --accent:#2f8cff; --danger:#ff5a5f; }
*{box-sizing:border-box}
body{margin:0;font-family:system-ui,-apple-system,Segoe UI,sans-serif;background:var(--bg);color:var(--text)}
header{padding:22px 24px 10px;max-width:1000px;margin:auto}
h1{margin:0 0 6px;font-size:26px}
.muted{color:var(--muted);font-size:14px}
.toolbar{display:flex;flex-wrap:wrap;gap:10px;align-items:center;margin:18px 0 12px}
button,.fake{background:var(--panel2);color:var(--text);border:1px solid var(--border);border-radius:10px;padding:10px 14px;font-size:15px;cursor:pointer}
button.primary{background:var(--accent);border-color:var(--accent);color:white}
button.danger{color:var(--danger)}
button:disabled{opacity:.45;cursor:default}
main{max-width:1000px;margin:auto;padding:0 24px 40px}
.path{font-weight:600;margin:10px 0;word-break:break-all}
.list{border:1px solid var(--border);border-radius:14px;overflow:hidden;background:var(--panel)}
.row{display:flex;align-items:center;gap:12px;padding:12px 14px;border-bottom:1px solid var(--border)}
.row:last-child{border-bottom:0}
.name{flex:1;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;text-align:left;background:none;border:0;padding:0;color:var(--text);font-size:16px;cursor:pointer}
.dir .name::before{content:"📁 "}
.file .name::before{content:"📄 "}
.size{color:var(--muted);font-size:13px;white-space:nowrap}
.row button{padding:7px 10px;font-size:13px}
.empty{padding:26px;text-align:center;color:var(--muted)}
input[type=file]{color:var(--muted);max-width:300px}
</style>
</head>
<body>
<header>
<h1>Tab5 file sharing</h1>
<div class="muted">Serving the Tab5 TF card on your local network. Sign in with the username and password shown on the Tab5; anyone with those credentials can modify these files.</div>
</header>
<main>
<div class="toolbar">
<button id="up">Up</button>
<button id="mkdir">New folder</button>
<button id="pick">Upload</button>
<input id="upload" type="file" multiple hidden>
<button id="refresh" class="primary">Refresh</button>
</div>
<div class="path" id="path">/</div>
<div class="list" id="list"><div class="empty">Loading...</div></div>
</main>
<script>
let cwd = "";
const listEl = document.getElementById("list");
const pathEl = document.getElementById("path");
const sizeText = n => n < 1024 ? n + " B" : (n < 1048576 ? (n / 1024).toFixed(1) + " KB" : (n / 1048576).toFixed(1) + " MB");
function full(name) { return cwd ? cwd + "/" + name : name; }
function join() { return "/" + cwd; }
function makeButton(label, cls, fn) { const b = document.createElement("button"); b.textContent = label; if (cls) b.className = cls; b.onclick = fn; return b; }
async function load() {
  pathEl.textContent = join();
  try {
    const r = await fetch("/api/list?path=" + encodeURIComponent(cwd));
    if (!r.ok) throw new Error("List failed");
    const items = await r.json();
    items.sort((a,b) => a.type === b.type ? a.name.localeCompare(b.name) : (a.type === "dir" ? -1 : 1));
    listEl.replaceChildren();
    if (items.length === 0) { const e = document.createElement("div"); e.className = "empty"; e.textContent = "This folder is empty."; listEl.append(e); return; }
    for (const item of items) {
      const row = document.createElement("div"); row.className = "row " + item.type;
      const name = document.createElement("button"); name.className = "name"; name.textContent = item.name;
      if (item.type === "dir") name.onclick = () => { cwd = full(item.name); load(); };
      else name.onclick = () => { location.href = "/api/download?path=" + encodeURIComponent(full(item.name)); };
      const size = document.createElement("span"); size.className = "size"; size.textContent = item.type === "dir" ? "Folder" : sizeText(item.size);
      row.append(name, size);
      if (item.type === "file") row.append(makeButton("Download", "", name.onclick));
      row.append(makeButton("Delete", "danger", async () => {
        if (!confirm("Delete " + item.name + "?")) return;
        const r = await fetch("/api/delete?path=" + encodeURIComponent(full(item.name)), {method:"DELETE"});
        if (!r.ok) alert("Delete failed");
        load();
      }));
      listEl.append(row);
    }
  } catch (e) {
    listEl.replaceChildren();
    const el = document.createElement("div"); el.className = "empty"; el.textContent = String(e); listEl.append(el);
  }
}
document.getElementById("up").onclick = () => { if (cwd) { cwd = cwd.split("/").slice(0,-1).join("/"); load(); } };
document.getElementById("refresh").onclick = load;
document.getElementById("pick").onclick = () => document.getElementById("upload").click();
document.getElementById("mkdir").onclick = async () => {
  const name = prompt("New folder name");
  if (!name) return;
  const r = await fetch("/api/mkdir?path=" + encodeURIComponent(full(name)), {method:"POST"});
  if (!r.ok) alert("Could not create the folder");
  load();
};
document.getElementById("upload").onchange = async (event) => {
  const files = [...event.target.files];
  for (const file of files) {
    const r = await fetch("/api/upload?path=" + encodeURIComponent(full(file.name)), {method:"PUT", body:file});
    if (!r.ok) alert("Upload failed: " + file.name);
  }
  event.target.value = "";
  load();
};
load();
</script>
</body>
</html>
)HTML";

static bool authorized(httpd_req_t *request)
{
    if (s_auth_b64[0] == '\0') {
        return false;
    }
    char header[SHARE_AUTH_MAX + 16];
    size_t length = httpd_req_get_hdr_value_len(request, "Authorization");
    if (length == 0 || length >= sizeof(header)) {
        return false;
    }
    if (httpd_req_get_hdr_value_str(request, "Authorization", header, sizeof(header)) != ESP_OK) {
        return false;
    }
    return strncmp(header, "Basic ", 6) == 0 && strcmp(header + 6, s_auth_b64) == 0;
}

static esp_err_t send_unauthorized(httpd_req_t *request)
{
    httpd_resp_set_status(request, "401 Unauthorized");
    httpd_resp_set_type(request, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(request, "WWW-Authenticate", "Basic realm=\"Tab5 file sharing\"");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, "Authentication required");
}

static void generate_password(void)
{
    for (size_t i = 0; i < SHARE_PASSWORD_LEN; ++i) {
        s_password[i] = s_password_alphabet[esp_random() % (sizeof(s_password_alphabet) - 1)];
    }
    s_password[SHARE_PASSWORD_LEN] = '\0';

    char plain[32];
    int plain_length = snprintf(plain, sizeof(plain), "%s:%s", SHARE_USERNAME, s_password);
    size_t encoded_length = 0;
    if (plain_length > 0 &&
        mbedtls_base64_encode((unsigned char *)s_auth_b64, sizeof(s_auth_b64) - 1,
                              &encoded_length, (const unsigned char *)plain,
                              (size_t)plain_length) == 0 &&
        encoded_length < sizeof(s_auth_b64)) {
        s_auth_b64[encoded_length] = '\0';
    } else {
        s_auth_b64[0] = '\0';
    }
}

static void clear_credentials(void)
{
    s_password[0] = '\0';
    s_auth_b64[0] = '\0';
}

static void copy_limited(char *destination, size_t capacity, const char *source)
{
    if (destination == NULL || capacity == 0) {
        return;
    }
    size_t length = strlen(source);
    if (length >= capacity) {
        length = capacity - 1;
    }
    memcpy(destination, source, length);
    destination[length] = '\0';
}

static void record_upload(const char *relative)
{
    char name[SHARE_SERVICE_UPLOAD_NAME_MAX];
    const char *base = strrchr(relative, '/');
    base = base != NULL ? base + 1 : relative;
    copy_limited(name, sizeof(name), base);

    taskENTER_CRITICAL(&s_event_lock);
    memcpy(s_upload_name, name, sizeof(s_upload_name));
    s_upload_seq++;
    taskEXIT_CRITICAL(&s_event_lock);
}

static bool url_decode(const char *source, char *destination, size_t capacity)
{
    size_t out = 0;
    for (size_t i = 0; source[i] != '\0'; ++i) {
        char c = source[i];
        if (c == '%') {
            if (source[i + 1] == '\0' || source[i + 2] == '\0' ||
                !isxdigit((unsigned char)source[i + 1]) ||
                !isxdigit((unsigned char)source[i + 2])) {
                return false;
            }
            char high = source[i + 1];
            char low = source[i + 2];
            int value = (isdigit((unsigned char)high) ? high - '0' : tolower((unsigned char)high) - 'a' + 10) * 16;
            value += isdigit((unsigned char)low) ? low - '0' : tolower((unsigned char)low) - 'a' + 10;
            c = (char)value;
            i += 2;
        } else if (c == '+') {
            c = ' ';
        }
        if (out + 1 >= capacity) {
            return false;
        }
        destination[out++] = c;
    }
    destination[out] = '\0';
    return true;
}

static bool query_value(httpd_req_t *request, const char *key, char *out, size_t out_size)
{
    size_t query_length = httpd_req_get_url_query_len(request) + 1;
    if (query_length <= 1) {
        out[0] = '\0';
        return true;
    }
    char *query = (char *)malloc(query_length);
    if (query == NULL) {
        return false;
    }
    char encoded[SHARE_QUERY_MAX];
    bool ok = false;
    if (httpd_req_get_url_query_str(request, query, query_length) == ESP_OK &&
        httpd_query_key_value(query, key, encoded, sizeof(encoded)) == ESP_OK) {
        ok = url_decode(encoded, out, out_size);
    } else {
        out[0] = '\0';
        ok = true;
    }
    free(query);
    return ok;
}

static bool build_full_path(const char *relative, char *full, size_t size, bool allow_root)
{
    if (relative[0] == '\0') {
        if (!allow_root) {
            return false;
        }
    }
    if (relative[0] == '/' || strchr(relative, '\\') != NULL) {
        return false;
    }
    const char *cursor = relative;
    while (*cursor != '\0') {
        while (*cursor == '/') {
            cursor++;
        }
        const char *start = cursor;
        while (*cursor != '\0' && *cursor != '/') {
            cursor++;
        }
        size_t length = (size_t)(cursor - start);
        if (length == 2 && start[0] == '.' && start[1] == '.') {
            return false;
        }
    }
    size_t root_length = strlen(STORAGE_SD_ROOT);
    size_t relative_length = strlen(relative);
    if (relative_length > 0 && relative[relative_length - 1] == '/' && !allow_root) {
        return false;
    }
    if (root_length + (relative_length > 0 ? relative_length + 1 : 0) >= size) {
        return false;
    }
    memcpy(full, STORAGE_SD_ROOT, root_length);
    if (relative_length > 0) {
        full[root_length] = '/';
        memcpy(full + root_length + 1, relative, relative_length + 1);
    } else {
        full[root_length] = '\0';
    }
    return true;
}

static esp_err_t send_text_error(httpd_req_t *request, const char *status, const char *message)
{
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(request, message);
}

static esp_err_t list_handler(httpd_req_t *request)
{
    char relative[SHARE_PATH_MAX];
    char full[SHARE_PATH_MAX + 8];
    if (!authorized(request)) {
        return send_unauthorized(request);
    }
    if (!query_value(request, "path", relative, sizeof(relative)) ||
        !build_full_path(relative, full, sizeof(full), true)) {
        return send_text_error(request, "400 Bad Request", "Invalid path");
    }

    DIR *directory = opendir(full);
    if (directory == NULL) {
        return send_text_error(request, "404 Not Found", "Folder not found");
    }

    cJSON *items = cJSON_CreateArray();
    if (items == NULL) {
        closedir(directory);
        return send_text_error(request, "500 Internal Server Error", "Out of memory");
    }

    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        char entry_path[SHARE_PATH_MAX + 8];
        size_t base_length = strlen(full);
        size_t name_length = strlen(entry->d_name);
        if (base_length + 1 + name_length >= sizeof(entry_path)) {
            continue;
        }
        memcpy(entry_path, full, base_length);
        entry_path[base_length] = '/';
        memcpy(entry_path + base_length + 1, entry->d_name, name_length + 1);
        struct stat info;
        if (stat(entry_path, &info) != 0) {
            continue;
        }
        cJSON *item = cJSON_CreateObject();
        if (item == NULL) {
            continue;
        }
        cJSON_AddStringToObject(item, "name", entry->d_name);
        cJSON_AddStringToObject(item, "type", S_ISDIR(info.st_mode) ? "dir" : "file");
        cJSON_AddNumberToObject(item, "size", (double)info.st_size);
        cJSON_AddItemToArray(items, item);
    }
    closedir(directory);

    char *json = cJSON_PrintUnformatted(items);
    cJSON_Delete(items);
    if (json == NULL) {
        return send_text_error(request, "500 Internal Server Error", "Out of memory");
    }
    httpd_resp_set_type(request, "application/json");
    esp_err_t result = httpd_resp_sendstr(request, json);
    free(json);
    return result;
}

static esp_err_t download_handler(httpd_req_t *request)
{
    char relative[SHARE_PATH_MAX];
    char full[SHARE_PATH_MAX + 8];
    if (!authorized(request)) {
        return send_unauthorized(request);
    }
    if (!query_value(request, "path", relative, sizeof(relative)) ||
        relative[0] == '\0' || !build_full_path(relative, full, sizeof(full), false)) {
        return send_text_error(request, "400 Bad Request", "Invalid path");
    }

    struct stat info;
    if (stat(full, &info) != 0 || S_ISDIR(info.st_mode)) {
        return send_text_error(request, "404 Not Found", "File not found");
    }
    FILE *file = fopen(full, "rb");
    if (file == NULL) {
        return send_text_error(request, "500 Internal Server Error", "Could not open file");
    }

    const char *base = strrchr(full, '/');
    base = base != NULL ? base + 1 : full;
    char safe_name[SHARE_PATH_MAX];
    size_t name_length = strlen(base);
    if (name_length >= sizeof(safe_name)) {
        name_length = sizeof(safe_name) - 1;
    }
    for (size_t i = 0; i < name_length; ++i) {
        char c = base[i];
        safe_name[i] = (c == '"' || c == '\r' || c == '\n') ? '_' : c;
    }
    safe_name[name_length] = '\0';

    char disposition[SHARE_PATH_MAX + 32];
    snprintf(disposition, sizeof(disposition), "attachment; filename=\"%s\"", safe_name);
    httpd_resp_set_type(request, "application/octet-stream");
    httpd_resp_set_hdr(request, "Content-Disposition", disposition);

    char buffer[4096];
    size_t read;
    while ((read = fread(buffer, 1, sizeof(buffer), file)) > 0) {
        if (httpd_resp_send_chunk(request, buffer, read) != ESP_OK) {
            fclose(file);
            return ESP_FAIL;
        }
    }
    fclose(file);
    return httpd_resp_send_chunk(request, NULL, 0);
}

static esp_err_t upload_handler(httpd_req_t *request)
{
    char relative[SHARE_PATH_MAX];
    char full[SHARE_PATH_MAX + 8];
    if (!authorized(request)) {
        return send_unauthorized(request);
    }
    if (!query_value(request, "path", relative, sizeof(relative)) ||
        relative[0] == '\0' || !build_full_path(relative, full, sizeof(full), false)) {
        return send_text_error(request, "400 Bad Request", "Invalid path");
    }
    if (relative[strlen(relative) - 1] == '/') {
        return send_text_error(request, "400 Bad Request", "Path must be a file");
    }

    char length_header[24];
    if (httpd_req_get_hdr_value_str(request, "Content-Length", length_header,
                                    sizeof(length_header)) != ESP_OK) {
        return send_text_error(request, "411 Length Required", "Content-Length required");
    }
    char *end = NULL;
    unsigned long long remaining = strtoull(length_header, &end, 10);
    if (end == length_header) {
        return send_text_error(request, "400 Bad Request", "Invalid Content-Length");
    }

    FILE *file = fopen(full, "wb");
    if (file == NULL) {
        return send_text_error(request, "500 Internal Server Error", "Could not create file");
    }
    char buffer[4096];
    while (remaining > 0) {
        size_t chunk = remaining > sizeof(buffer) ? sizeof(buffer) : (size_t)remaining;
        int received = httpd_req_recv(request, buffer, chunk);
        if (received <= 0) {
            fclose(file);
            return send_text_error(request, "500 Internal Server Error", "Upload interrupted");
        }
        if (fwrite(buffer, 1, (size_t)received, file) != (size_t)received) {
            fclose(file);
            return send_text_error(request, "500 Internal Server Error", "Could not write file");
        }
        remaining -= (unsigned long long)received;
    }
    if (fclose(file) != 0) {
        return send_text_error(request, "500 Internal Server Error", "Could not write file");
    }
    record_upload(relative);
    httpd_resp_set_type(request, "text/plain");
    return httpd_resp_sendstr(request, "OK");
}

static esp_err_t mkdir_handler(httpd_req_t *request)
{
    char relative[SHARE_PATH_MAX];
    char full[SHARE_PATH_MAX + 8];
    if (!authorized(request)) {
        return send_unauthorized(request);
    }
    if (!query_value(request, "path", relative, sizeof(relative)) ||
        relative[0] == '\0' || !build_full_path(relative, full, sizeof(full), false)) {
        return send_text_error(request, "400 Bad Request", "Invalid path");
    }
    if (mkdir(full, 0777) != 0) {
        return send_text_error(request, "409 Conflict", "Could not create folder");
    }
    return httpd_resp_sendstr(request, "OK");
}

static esp_err_t delete_handler(httpd_req_t *request)
{
    char relative[SHARE_PATH_MAX];
    char full[SHARE_PATH_MAX + 8];
    if (!authorized(request)) {
        return send_unauthorized(request);
    }
    if (!query_value(request, "path", relative, sizeof(relative)) ||
        relative[0] == '\0' || !build_full_path(relative, full, sizeof(full), false)) {
        return send_text_error(request, "400 Bad Request", "Invalid path");
    }
    struct stat info;
    if (stat(full, &info) != 0) {
        return send_text_error(request, "404 Not Found", "Item not found");
    }
    int result = S_ISDIR(info.st_mode) ? rmdir(full) : remove(full);
    if (result != 0) {
        return send_text_error(request, "409 Conflict", "Could not delete item");
    }
    return httpd_resp_sendstr(request, "OK");
}

static esp_err_t index_handler(httpd_req_t *request)
{
    if (!authorized(request)) {
        return send_unauthorized(request);
    }
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    return httpd_resp_send(request, INDEX_HTML, HTTPD_RESP_USE_STRLEN);
}

static const httpd_uri_t s_routes[] = {
    { .uri = "/", .method = HTTP_GET, .handler = index_handler },
    { .uri = "/api/list", .method = HTTP_GET, .handler = list_handler },
    { .uri = "/api/download", .method = HTTP_GET, .handler = download_handler },
    { .uri = "/api/upload", .method = HTTP_PUT, .handler = upload_handler },
    { .uri = "/api/mkdir", .method = HTTP_POST, .handler = mkdir_handler },
    { .uri = "/api/delete", .method = HTTP_DELETE, .handler = delete_handler },
};

bool share_service_is_running(void)
{
    return s_server != NULL;
}

const char *share_service_username(void)
{
    return SHARE_USERNAME;
}

const char *share_service_password(void)
{
    return s_password;
}

bool share_service_take_upload(char *name, size_t name_size, uint32_t *count)
{
    char latest[SHARE_SERVICE_UPLOAD_NAME_MAX];
    uint32_t pending = 0;
    bool have = false;

    taskENTER_CRITICAL(&s_event_lock);
    if (s_upload_seq != s_upload_seen) {
        pending = s_upload_seq - s_upload_seen;
        s_upload_seen = s_upload_seq;
        memcpy(latest, s_upload_name, sizeof(latest));
        have = true;
    }
    taskEXIT_CRITICAL(&s_event_lock);

    if (!have) {
        return false;
    }
    if (name != NULL && name_size > 0) {
        copy_limited(name, name_size, latest);
    }
    if (count != NULL) {
        *count = pending;
    }
    return true;
}

esp_err_t share_service_start(void)
{
    if (s_server != NULL) {
        return ESP_OK;
    }
    if (!wifi_manager_is_connected()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!storage_sd_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }

    generate_password();
    taskENTER_CRITICAL(&s_event_lock);
    s_upload_seq = 0;
    s_upload_seen = 0;
    s_upload_name[0] = '\0';
    taskEXIT_CRITICAL(&s_event_lock);

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = sizeof(s_routes) / sizeof(s_routes[0]) + 1;
    config.stack_size = 12288;
    config.lru_purge_enable = true;
    esp_err_t result = httpd_start(&s_server, &config);
    if (result != ESP_OK) {
        s_server = NULL;
        clear_credentials();
        ESP_LOGE(TAG, "Could not start web server: %s", esp_err_to_name(result));
        return result;
    }
    for (size_t i = 0; i < sizeof(s_routes) / sizeof(s_routes[0]); ++i) {
        result = httpd_register_uri_handler(s_server, &s_routes[i]);
        if (result != ESP_OK) {
            httpd_stop(s_server);
            s_server = NULL;
            clear_credentials();
            return result;
        }
    }
    ESP_LOGI(TAG, "Browser file sharing started on port 80");
    return ESP_OK;
}

void share_service_stop(void)
{
    if (s_server != NULL) {
        httpd_stop(s_server);
        s_server = NULL;
        clear_credentials();
        taskENTER_CRITICAL(&s_event_lock);
        s_upload_seq = 0;
        s_upload_seen = 0;
        s_upload_name[0] = '\0';
        taskEXIT_CRITICAL(&s_event_lock);
        ESP_LOGI(TAG, "Browser file sharing stopped");
    }
}
