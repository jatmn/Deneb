/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "../src/screens/screen_network.c"
#include <assert.h>
#include <fcntl.h>
#include <sys/stat.h>

static pthread_t ui_thread;
static pthread_mutex_t worker_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t worker_cond = PTHREAD_COND_INITIALIZER;
static bool worker_waiting;
static bool worker_released;
static net_usb_config_result_t worker_usb_result = NET_USB_CONFIG_FOUND;
static lv_timer_cb_t active_callback;
static int timer_token;
static int label_token;
static int switch_token;
static int hostname_token;
static char shown[128];
static char shown_hostname[96];
static char running_name[65] = "deneb";
static bool fail_hostname;

#ifdef DENEB_IMAGE_BOOT
#define EXPECTED_ETH "network.lan"
#define WRONG_ETH "network.wan"
#else
#define EXPECTED_ETH "network.wan"
#define WRONG_ETH "network.lan"
#endif

static bool fail_network_restart;
static bool fail_network_reload;
static bool ethernet_static;
static bool fail_ntp_restart;

static void hold_worker(void)
{
    assert(!pthread_equal(pthread_self(), ui_thread));
    pthread_mutex_lock(&worker_lock);
    worker_waiting = true;
    pthread_cond_signal(&worker_cond);
    while (!worker_released)
        pthread_cond_wait(&worker_cond, &worker_lock);
    pthread_mutex_unlock(&worker_lock);
}

/* The touchscreen checks for the file before starting the worker. */
net_usb_config_result_t __wrap_net_find_usb_config(const char *filename,
                                                  char *path, int size)
{
    assert(pthread_equal(pthread_self(), ui_thread));
    snprintf(path, size, "%s", filename);
    return NET_USB_CONFIG_FOUND;
}

/* The worker reads the whole file once, from the fixture directory. */
net_usb_config_result_t __wrap_net_read_usb_config(const char *filename, char *text,
                                                  size_t size, size_t *length)
{
    assert(!pthread_equal(pthread_self(), ui_thread));
    hold_worker();
    if (worker_usb_result != NET_USB_CONFIG_FOUND) {
        *length = 0;
        return worker_usb_result;
    }
#ifdef NET_USB_IMPORT_CHILD
    /* The installed reader runs in a child: see deneb-usb-tests. */
    int fd = open(filename, O_RDONLY);
    ssize_t n = fd >= 0 ? read(fd, text, size - 1) : -1;
    assert(fd >= 0 && n >= 0 && (size_t)n < size - 1 && !close(fd));
    text[n] = '\0';
    *length = (size_t)n;
    return NET_USB_CONFIG_FOUND;
#else
    return net_read_config_file(filename, text, size, length);
#endif
}

FILE *__real_popen(const char *command, const char *mode);
FILE *__wrap_popen(const char *command, const char *mode)
{
    if (!strcmp(command, "uci -q changes network"))
        hold_worker();
    return __real_popen(command, mode);
}

int __real_system(const char *command);
int __wrap_system(const char *command)
{
    assert(command);
    hold_worker();
    if (!strcmp(command, "uci revert " EXPECTED_ETH))
        return __real_system(command);
    if (strstr(command, "/etc/init.d/network reload")) {
        ethernet_static = false;
        if (fail_network_reload)
            return 1;
    }
    if (fail_network_restart && strstr(command, "/etc/init.d/network restart"))
        return 1;
    if (!strcmp(command, "uci set " EXPECTED_ETH ".proto='static'"))
        ethernet_static = true;
    FILE *file = fopen("uci-calls", "a");
    assert(file && fprintf(file, "%s\n", command) > 0 && !fclose(file));
    return fail_ntp_restart && strstr(command, "/etc/init.d/sysntpd restart");
}

int __wrap_gethostname(char *name, size_t size)
{
    return snprintf(name, size, "%s", running_name) < (int)size ? 0 : -1;
}

int __wrap_sethostname(const char *name, size_t length)
{
    assert(!pthread_equal(pthread_self(), ui_thread));
    assert(length == strlen(name) && length < sizeof(running_name));
    if (fail_hostname)
        return -1;
    memcpy(running_name, name, length + 1);
    FILE *file = fopen("uci-calls", "a");
    assert(file && fprintf(file, "sethostname %s\n", name) > 0 && !fclose(file));
    return 0;
}

void __wrap_net_read_command(char *buf, size_t size, const char *command)
{
    const char *value = "";
    assert(!strstr(command, WRONG_ETH "."));
    if (strstr(command, "wireless.sta.ssid")) value = "Fixture Wi-Fi";
    if (strstr(command, "system.@system[0].hostname")) value = running_name;
    if (strstr(command, "addr show eth0")) value = "wire";
    if (strstr(command, "get " EXPECTED_ETH ".proto")) value = ethernet_static ? "static" : "dhcp";
    snprintf(buf, size, "%s", value);
}

const char *__real_locale_get(const char *key);
const char *__wrap_locale_get(const char *key)
{
    assert(pthread_equal(pthread_self(), ui_thread));
    const char *text = __real_locale_get(key);
    assert(text && *text && strcmp(text, key));
    return text;
}

int __real_locale_format_s(char *out, size_t size, const char *key, const char *arg);
int __wrap_locale_format_s(char *out, size_t size, const char *key, const char *arg)
{
    assert(pthread_equal(pthread_self(), ui_thread));
    return __real_locale_format_s(out, size, key, arg);
}

int __real_locale_format_ss(char *out, size_t size, const char *key,
                            const char *first, const char *second);
int __wrap_locale_format_ss(char *out, size_t size, const char *key,
                            const char *first, const char *second)
{
    assert(pthread_equal(pthread_self(), ui_thread));
    return __real_locale_format_ss(out, size, key, first, second);
}

lv_timer_t *lv_timer_create(lv_timer_cb_t callback, uint32_t period, void *data)
{
    assert(!active_callback && period == 200 && data == NULL);
    active_callback = callback;
    return (lv_timer_t *)&timer_token;
}

void lv_timer_delete(lv_timer_t *timer)
{
    assert(timer == (lv_timer_t *)&timer_token && active_callback);
    active_callback = NULL;
}

void lv_obj_add_flag(lv_obj_t *obj, lv_obj_flag_t flag) { (void)obj; (void)flag; }
void lv_obj_remove_flag(lv_obj_t *obj, lv_obj_flag_t flag) { (void)obj; (void)flag; }
void lv_obj_add_state(lv_obj_t *obj, lv_state_t state) { (void)obj; (void)state; }
void lv_obj_remove_state(lv_obj_t *obj, lv_state_t state) { (void)obj; (void)state; }
bool lv_obj_has_state(const lv_obj_t *obj, lv_state_t state)
{
    assert(obj == wifi_switch && state == LV_STATE_CHECKED);
    return false;
}

void lv_label_set_text(lv_obj_t *obj, const char *text)
{
    if (obj == hostname_label) {
        snprintf(shown_hostname, sizeof(shown_hostname), "%s", text);
        return;
    }
    assert(obj == status_label);
    snprintf(shown, sizeof(shown), "%s", text);
}

/* Only an open page reads its labels again. */
char *lv_label_get_text(const lv_obj_t *obj) { (void)obj; abort(); }

static void write_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "w");
    assert(file && fputs(text, file) >= 0 && fclose(file) == 0);
}

static void expect_uci_call(const char *call)
{
    FILE *file = fopen("uci-calls", "r");
    assert(file);
    char line[256];
    bool found = false;
    while (fgets(line, sizeof(line), file)) {
        assert(!strstr(line, WRONG_ETH "."));
        if (strcmp(line, call) == 0)
            found = true;
    }
    assert(fclose(file) == 0 && found);
}

static void expect_no_uci_call(const char *part)
{
    FILE *file = fopen("uci-calls", "r");
    assert(file);
    char line[256];
    while (fgets(line, sizeof(line), file))
        assert(!strstr(line, part));
    assert(fclose(file) == 0);
}

/* Every call logged by an import that saves and uses a new name. The
 * network restart sends that name to DHCP, so it comes last. */
static void expect_rename(const char *name, const char *dhcp_option)
{
    const char *const calls[] = {
        "sethostname %s\n", "3|set|ultimaker.option.printer_name=%s\n",
        "3|set|system.@system[0].hostname=%s\n", dhcp_option,
        "3|commit|ultimaker\n", "3|commit|system\n", "3|commit|network\n",
        "/etc/init.d/network restart"
    };
    FILE *file = fopen("uci-calls", "r");
    assert(file);
    char line[256], expected[256];
    size_t next = 0;
    while (next < sizeof(calls) / sizeof(*calls) && fgets(line, sizeof(line), file)) {
        snprintf(expected, sizeof(expected), calls[next], name);
        if (strstr(line, expected))
            next++;
    }
    assert(!fclose(file) && next == sizeof(calls) / sizeof(*calls));
    assert(!strcmp(running_name, name) && !strcmp(shown_hostname, name));
}

static void start(void (*event)(lv_event_t *))
{
    pthread_mutex_lock(&worker_lock);
    worker_waiting = false;
    worker_released = false;
    pthread_mutex_unlock(&worker_lock);

    event(NULL);
    assert(active_callback && network_busy());
    pthread_mutex_lock(&worker_lock);
    while (!worker_waiting)
        pthread_cond_wait(&worker_cond, &worker_lock);
    pthread_mutex_unlock(&worker_lock);
    active_callback((lv_timer_t *)&timer_token);
    assert(active_callback && network_busy());
}

static void finish(const char *expected)
{
    pthread_mutex_lock(&worker_lock);
    worker_released = true;
    pthread_cond_signal(&worker_cond);
    pthread_mutex_unlock(&worker_lock);

    for (int i = 0; i < 2000 && atomic_load(&job_running); i++)
        usleep(1000);
    assert(!atomic_load(&job_running) && network_busy());
    active_callback((lv_timer_t *)&timer_token);
    assert(!active_callback && !network_busy());
    assert(strcmp(shown, expected) == 0);
}

static wifi_result_t parse_wifi(const char *text, wifi_config_t *cfg)
{
    return wifi_setup_parse_text(text, strlen(text), cfg);
}

static eth_result_t parse_eth(const char *text, eth_config_t *cfg)
{
    return eth_setup_parse_text(text, strlen(text), cfg);
}

static bool cleared(const void *data, size_t size)
{
    const unsigned char *bytes = data;
    for (size_t i = 0; i < size; ++i)
        if (bytes[i])
            return false;
    return true;
}

/* Files from the drive are untrusted. Every bound is exact: a value is
 * accepted whole or the file is refused, never shortened or split. */
static void check_parsers(void)
{
    wifi_config_t wifi;
    eth_config_t eth;
    char text[NET_CONFIG_MAX_FILE + 64];

    /* A byte order mark, CRLF endings, comments, aliases and unknown keys. */
    assert(parse_wifi("\xEF\xBB\xBF# home\r\n; note\r\n\r\nSSID = Caf\xC3\xA9 \r\n"
                      "pass=12345678\r\nsecurity=WPA2\r\nregion=de\r\nfuture=1\r\n", &wifi) == WIFI_OK);
    assert(!strcmp(wifi.ssid, "Caf\xC3\xA9") && !strcmp(wifi.password, "12345678"));
    assert(!strcmp(wifi.encryption, "psk2") && !strcmp(wifi.country, "DE") && wifi.valid);
    assert(parse_wifi("ssid=Open\n", &wifi) == WIFI_OK && !strcmp(wifi.encryption, "none") &&
           !strcmp(wifi.country, "US"));
    assert(parse_wifi("ssid=Three\npassword=x\nencryption=wpa3\n", &wifi) == WIFI_OK &&
           !strcmp(wifi.encryption, "sae"));
    memcpy(text, "ssid=x\npsk=", 11);
    memset(text + 11, 'A', 64);
    strcpy(text + 75, "\n");
    assert(parse_wifi(text, &wifi) == WIFI_OK && strlen(wifi.password) == 64);
    assert(parse_wifi("ssid=Old\npassword=abcde\nencryption=wep\n", &wifi) == WIFI_OK);
    assert(parse_wifi("ssid=12345678901234567890123456789012\n", &wifi) == WIFI_OK);
    assert(parse_wifi("ssid=x\nip=192.0.2.9\nmask=255.255.255.0\ngw=192.0.2.1\n"
                      "dns=192.0.2.53;2001:db8::1\nntp=0.pool.ntp.org 192.0.2.123\n"
                      "hostname=deneb-1.lab\n", &wifi) == WIFI_OK);

    /* No SSID, or only spaces. */
    assert(parse_wifi("", &wifi) == WIFI_ERR_NO_SSID && cleared(&wifi, sizeof(wifi)));
    assert(parse_wifi("ssid=   \npassword=12345678\n", &wifi) == WIFI_ERR_NO_SSID &&
           cleared(&wifi, sizeof(wifi)));

    /* Refused, and nothing from the file is kept. */
    static const char *const bad_wifi[] = {
        "ssid=123456789012345678901234567890123\n",                 /* SSID over 32 bytes */
        "ssid=a\tb\n",                                              /* control byte in SSID */
        "ssid=x\npassword=1234567\n",                               /* WPA passphrase too short */
        "ssid=x\npassword=zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz\n",  /* 64 bytes, not hexadecimal */
        "ssid=x\npassword=caf\xC3\xA9 key\n",                       /* WPA passphrase not ASCII */
        "ssid=x\npassword=12345678\nencryption=none\n",             /* open with a password */
        "ssid=x\nencryption=sae\n",                                 /* WPA3 without a password */
        "ssid=x\npassword=abcd\nencryption=wep\n",                  /* WEP length */
        "ssid=x\npassword=12345678\nencryption=wpa4\n",             /* unknown encryption */
        "ssid=x\nssid=y\n",                                         /* repeated setting */
        "ssid=x\npassword=12345678\nkey=87654321\n",                /* repeated through an alias */
        "ssid=x\ncountry=USA\n", "ssid=x\ncountry=1A\n",            /* country code */
        "ssid=x\nip=192.0.2.300\n", "ssid=x\ngateway=router\n",     /* addresses */
        "ssid=x\ndns=192.0.2.1 resolver\n", "ssid=x\nntp=pool..ntp.org\n",
        "ssid=x\nhostname=-deneb\n", "ssid=x\nhostname=deneb_1\n",
        "ssid=x\nthis line has no separator\n", "ssid=x\n=value\n",
        "ssid=x\rpassword=12345678\n",                              /* bare CR */
        "ssid=x\npassword=1234\x7f" "5678\n",
    };
    for (size_t i = 0; i < sizeof(bad_wifi) / sizeof(*bad_wifi); ++i) {
        memset(&wifi, 0xa5, sizeof(wifi));
        assert(parse_wifi(bad_wifi[i], &wifi) == WIFI_ERR_PARSE && cleared(&wifi, sizeof(wifi)));
    }
    /* A NUL byte ends nothing early: the whole length is checked. */
    assert(wifi_setup_parse_text("ssid=x\n\0ssid=y\n", 15, &wifi) == WIFI_ERR_PARSE);

    /* A line of 255 bytes fits. One more byte is refused, never split
     * into a second setting. */
    memset(text, '#', 255);
    strcpy(text + 255, "\nssid=x\n");
    assert(parse_wifi(text, &wifi) == WIFI_OK);
    memset(text, '#', 250);
    strcpy(text + 250, "ssid=y\nssid=x\n");
    assert(parse_wifi(text, &wifi) == WIFI_ERR_PARSE);
    memset(text, 'x', 73);
    memcpy(text, "hostname=", 9);
    strcpy(text + 73, "\nssid=x\n");
    assert(parse_wifi(text, &wifi) == WIFI_ERR_PARSE);

    /* Ethernet: an empty file means DHCP. */
    assert(parse_eth("", &eth) == ETH_OK && eth.valid && !eth.ip_address[0]);
    assert(parse_eth("# reset\n", &eth) == ETH_OK && !eth.ip_address[0]);
    assert(parse_eth("ip_address=192.0.2.80\nsubnet=255.255.255.0\nrouter=192.0.2.1\n"
                     "nameserver=192.0.2.53, 192.0.2.54\ntime_server=ntp.example\n"
                     "host=bench\n", &eth) == ETH_OK && !strcmp(eth.ip_address, "192.0.2.80"));
    static const char *const bad_eth[] = {
        "ip=192.0.2.80\nip=192.0.2.81\n", "ip=fe80::1\n", "netmask=24\n",
        "hostname=a b\n", "ip=192.0.2.80 \x01\n", "gateway\n",
    };
    for (size_t i = 0; i < sizeof(bad_eth) / sizeof(*bad_eth); ++i) {
        memset(&eth, 0xa5, sizeof(eth));
        assert(parse_eth(bad_eth[i], &eth) == ETH_ERR_PARSE && cleared(&eth, sizeof(eth)));
    }

    /* The example files in the source tree stay importable. */
    static const char *const examples[] = {NETWORK_EXAMPLES "/wifi.txt.example",
                                           NETWORK_EXAMPLES "/eth.txt.example"};
    for (int i = 0; i < 2; ++i) {
        FILE *file = fopen(examples[i], "rb");
        size_t length = file ? fread(text, 1, sizeof(text), file) : 0;
        assert(file && length && length <= NET_CONFIG_MAX_FILE && !fclose(file));
        assert(i ? eth_setup_parse_text(text, length, &eth) == ETH_OK
                 : wifi_setup_parse_text(text, length, &wifi) == WIFI_OK);
    }
}

#ifndef NET_USB_IMPORT_CHILD
/* Builds without the USB owner read an already mounted file with the same
 * limits. They never follow a link or open a FIFO. */
static void check_file_reads(void)
{
    char text[NET_CONFIG_MAX_FILE + 1], big[NET_CONFIG_MAX_FILE + 2];
    size_t length;
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    write_file("limit.txt", big + 1);
    assert(net_read_config_file("limit.txt", text, sizeof(text), &length) == NET_USB_CONFIG_FOUND &&
           length == NET_CONFIG_MAX_FILE && !text[length]);
    write_file("large.txt", big);
    assert(net_read_config_file("large.txt", text, sizeof(text), &length) == NET_USB_CONFIG_INVALID &&
           !length && !text[0]);
    assert(net_read_config_file("limit.txt", text, NET_CONFIG_MAX_FILE, &length) ==
           NET_USB_CONFIG_FAILED);
    assert(!symlink("limit.txt", "link.txt") && !mkfifo("fifo.txt", 0600));
    assert(net_read_config_file("link.txt", text, sizeof(text), &length) == NET_USB_CONFIG_INVALID);
    assert(net_read_config_file("fifo.txt", text, sizeof(text), &length) == NET_USB_CONFIG_INVALID);
    assert(net_read_config_file("absent.txt", text, sizeof(text), &length) == NET_USB_CONFIG_NO_FILE);
    assert(!unlink("limit.txt") && !unlink("large.txt") && !unlink("link.txt") && !unlink("fifo.txt"));

    /* Each failed read names its own message. */
    assert(!strcmp(net_usb_config_error(NET_USB_CONFIG_NO_USB, "missing", "invalid"), NET_NO_USB_KEY));
    assert(!strcmp(net_usb_config_error(NET_USB_CONFIG_NO_FILE, "missing", "invalid"), "missing"));
    assert(!strcmp(net_usb_config_error(NET_USB_CONFIG_INVALID, "missing", "invalid"), "invalid"));
    assert(!strcmp(net_usb_config_error(NET_USB_CONFIG_BUSY, "missing", "invalid"), "usb.busy"));
    assert(!strcmp(net_usb_config_error(NET_USB_CONFIG_FAILED, "missing", "invalid"), "usb.read_failed"));
}
#endif

/* An import only configures the station and the wired client. It never
 * enables an access point or a DHCP server. */
static void expect_client_only(void)
{
    FILE *file = fopen("uci-calls", "r");
    assert(file);
    char line[256];
    while (fgets(line, sizeof(line), file))
        assert(!strstr(line, "dhcp.") && !strstr(line, ".mode") &&
               !strstr(line, "wireless.ap.disabled='0'"));
    assert(!fclose(file));
}

static bool uci_called(const char *operation, const char *package)
{
    char expected[64], line[256];
    bool found = false;
    snprintf(expected, sizeof(expected), "3|%s|%s\n", operation, package);
    FILE *file = fopen("uci-calls", "r");
    assert(file);
    while (fgets(line, sizeof(line), file))
        found |= !strcmp(line, expected);
    assert(!fclose(file));
    return found;
}

static void read_store(const char *directory, const char *package, char text[1024])
{
    char path[64];
    snprintf(path, sizeof(path), "%s/%s", directory, package);
    FILE *file = fopen(path, "r");
    assert(file);
    size_t length = fread(text, 1, 1023, file);
    assert(length < 1023 && !fclose(file));
    text[length] = '\0';
}

/* Fail to save each package in turn, then to change the running name. The
 * saved files stay as they were, also those saved before the failure. uci
 * get returns staged settings, so none stay. */
static void check_failed_save(void (*import)(lv_event_t *), const char *key,
                              const char *const packages[], size_t count)
{
    char before[4][1024], text[1024], flag[64];
    bool named = !strcmp(packages[0], "ultimaker");
    assert(count <= 4 && !strcmp(running_name, "fixture"));
    for (size_t i = 0; i < count; i++)
        read_store("config", packages[i], before[i]);
    for (size_t failed = 0; failed < count + named; failed++) {
        fail_hostname = failed == count;
        if (!fail_hostname) {
            snprintf(flag, sizeof(flag), "fail-%s", packages[failed]);
            write_file(flag, "");
        }
        assert(!unlink("uci-calls"));
        start(import);
        finish(locale_get(key));
        for (size_t i = 0; i < count; i++) {
            assert(uci_called("commit", packages[i]) == (!fail_hostname && i <= failed));
            assert(uci_called("import", packages[i]) == (!fail_hostname && i < failed));
            read_store("config", packages[i], text);
            assert(!strcmp(text, before[i]));
            read_store("staged", packages[i], text);
            assert(!text[0]);
        }
        expect_no_uci_call("restart");
        assert(!strcmp(running_name, "fixture") && !strcmp(shown_hostname, "fixture"));
        assert(fail_hostname || !unlink(flag));
    }
    fail_hostname = false;
}

int main(void)
{
    ui_thread = pthread_self();
    char directory[] = "./deneb-network-locale-XXXXXX";
    int original_directory = open(".", O_RDONLY);
    assert(original_directory >= 0 && mkdtemp(directory) && chdir(directory) == 0);
    /* Like uci: set stages a change, commit and import replace the file. */
    write_file("uci", "#!/bin/sh\nstage=staged\n"
                      "case $1 in\n"
                      "-P) [ \"$3\" = set ] || exit 1; stage=$2; shift 2;;\n"
                      "-p) [ \"$3\" != set ] || exit 1; stage=$2; shift 2;;\n"
                      "-t) exit 1;;\nesac\n"
                      "count=$#\n[ \"$1\" != -q ] || shift\n"
                      "printf '%s|%s|%s\\n' \"$count\" \"$1\" \"$2\" >> uci-calls\n"
                      "case $1 in\n"
                      "changes) [ ! -e fail-changes ] && /bin/cat \"staged/$2\";;\n"
                      "show) [ \"$2\" = " EXPECTED_ETH " ] || exit 1\n"
                      "if [ \"$stage\" = staged ]; then stage=config; fi\n"
                      /* UCI prints a whole address list on one line. */
                      "long_list() {\n"
                      "  printf '%s.%s=' \"$2\" \"$1\"\n"
                      "  for n in 1 2 3 4 5 6 7 8; do printf \" '2001:db8:1234:5678:1234:5678:9abc:%s'\" \"$n\"; done\n"
                      "  echo\n}\n"
                      "long_list ip6addr \"$2\"\n"
                      "if ! /bin/grep -Fqx \"$2.dns=\" \"$stage/network\"; then long_list dns \"$2\"; fi\n"
                      "if /bin/grep -Fqx \"$2.proto=dhcp\" \"$stage/network\"; then\n"
                      "  echo \"$2.proto='dhcp'\"\nelse echo \"$2.proto='static'\"; fi\n"
                      "if ! /bin/grep -Fqx \"$2.hostname=\" \"$stage/network\"; then\n"
                      "  echo \"$2.hostname='old'\"; fi;;\n"
                      "set) [ ! -e \"fail-$2\" ] || exit 1\n"
                      "[ ! -e \"drop-$2\" ] || exit 0\n"
                      "if [ -e concurrent ]; then /bin/cat concurrent > staged/network; fi\n"
                      "echo \"$2\" >> \"$stage/${2%%.*}\";;\n"
                      "revert) : > \"staged/${2%%.*}\";;\n"
                      "import) /bin/cat > new && /bin/mv new \"config/$2\";;\n"
                      "commit) [ ! -e \"fail-$2\" ] || exit 1\n"
                      "[ ! -e lost-commit ] || exit 0\n"
                      "/bin/cat \"config/$2\" \"$stage/$2\" > new && /bin/mv new \"config/$2\" &&\n"
                      ": > \"$stage/$2\";;\nesac\n");
    static const char *const packages[] = {"ultimaker", "system", "wireless", "network"};
    static const char *const eth_packages[] = {"ultimaker", "system", "network"};
    assert(!mkdir("config", 0700) && !mkdir("staged", 0700));
    for (size_t i = 0; i < 4; i++) {
        char path[32];
        snprintf(path, sizeof(path), "config/%s", packages[i]);
        write_file(path, "installed\n");
        snprintf(path, sizeof(path), "staged/%s", packages[i]);
        write_file(path, "");
    }
    assert(chmod("uci", 0700) == 0 && setenv("PATH", ".", 1) == 0);
    write_file("wifi.txt", "ssid=Fixture Network\npassword=Bob's $guest key\ncountry=ca\n");
    write_file("eth.txt", "ip=192.0.2.80\ndns=192.0.2.53, 192.0.2.54\n"
                          "gateway=192.0.2.1\nnetmask=255.255.255.0\nhostname=fixture\n");
    write_file("fixture.json",
        "{\"network.wifi_configured_fmt\":\"New Wi-Fi %s\","
        "\"network.eth_static_fmt\":\"New Ethernet %s\","
        "\"network.wifi_disabled\":\"New Wi-Fi off\","
        "\"network.no_wifi_txt\":\"New missing Wi-Fi file\"}");
    check_parsers();
#ifndef NET_USB_IMPORT_CHILD
    check_file_reads();
#endif
    status_label = (lv_obj_t *)&label_token;
    hostname_label = (lv_obj_t *)&hostname_token;

    assert(locale_init("en") == 0);
    start(import_wifi_cb);
    assert(locale_set("fixture") == 0);
    finish("New Wi-Fi Fixture Network");
    expect_no_uci_call("hostname");
    expect_no_uci_call("ultimaker");
    assert(uci_called("commit", "wireless") && uci_called("commit", "network"));
    assert(!strcmp(running_name, "deneb") && !strcmp(shown_hostname, "deneb"));

    start(import_eth_cb);
    finish("New Ethernet 192.0.2.80");
    expect_client_only();
    expect_uci_call("2|set|wireless.radio0.country=CA\n");
    expect_uci_call("2|set|wireless.sta.ssid=Fixture Network\n");
    expect_uci_call("2|set|wireless.sta.key=Bob's $guest key\n");
    /* wifi.txt has no hostname, so a name the owner chose stays. */
    expect_no_uci_call("network.wwan.hostname");
    expect_uci_call("2|set|" EXPECTED_ETH ".ipaddr=192.0.2.80\n");
    expect_uci_call("2|set|" EXPECTED_ETH ".netmask=255.255.255.0\n");
    expect_uci_call("2|set|" EXPECTED_ETH ".gateway=192.0.2.1\n");
    expect_rename("fixture", "3|set|" EXPECTED_ETH ".hostname=%s\n");
    expect_uci_call("2|add_list|" EXPECTED_ETH ".dns=192.0.2.53\n");
    expect_uci_call("2|add_list|" EXPECTED_ETH ".dns=192.0.2.54\n");
    char status[80];
    assert(eth_setup_is_static());
    eth_setup_get_status(status, sizeof(status));
    assert(!strcmp(status, "wire (static)"));

    /* Neither a preexisting interface edit nor one staged during the reset
     * should be saved or discarded by the touchscreen. */
    char before[1024], after[1024];
    read_store("config", "network", before);
    const char edit[] = EXPECTED_ETH ".metric=7\n";
    for (int concurrent = 0; concurrent <= 1; ++concurrent) {
        assert(!unlink("uci-calls"));
        write_file(concurrent ? "concurrent" : "staged/network", edit);
        start(reset_eth_cb);
        finish("Failed to save Ethernet config");
        read_store("config", "network", after);
        assert(!strcmp(before, after));
        read_store("staged", "network", after);
        assert(!strcmp(edit, after));
        expect_no_uci_call("commit");
        expect_no_uci_call("revert");
        expect_no_uci_call("reload");
        if (concurrent)
            assert(!unlink("concurrent"));
        write_file("staged/network", "");
    }

    /* A failed read, write or commit leaves the fixed address saved. */
    const char *const failures_at[] = {
        "drop-" EXPECTED_ETH ".proto=dhcp", "drop-" EXPECTED_ETH ".hostname=", "lost-commit",
        "drop-" EXPECTED_ETH ".dns=",
        "fail-changes", "fail-" EXPECTED_ETH ".proto=dhcp", "fail-" EXPECTED_ETH ".hostname=", "fail-network"
    };
    for (size_t i = 0; i < sizeof(failures_at) / sizeof(*failures_at); i++) {
        assert(!unlink("uci-calls"));
        write_file(failures_at[i], "");
        start(reset_eth_cb);
        finish("Failed to save Ethernet config");
        read_store("config", "network", after);
        assert(!strcmp(before, after));
        read_store("staged", "network", after);
        assert(!*after);
        if (!strncmp(failures_at[i], "drop-", 5))
            expect_no_uci_call("commit");
        if (!strcmp(failures_at[i], "lost-commit"))
            expect_uci_call("2|commit|network\n");
        expect_no_uci_call("restart");
        expect_no_uci_call("reload");
        assert(!unlink(failures_at[i]));
    }

    assert(!unlink("uci-calls"));
    start(reset_eth_cb);
    reset_eth_cb(NULL); /* A second tap cannot replace the pending job. */
    finish("Ethernet reset to DHCP");
    read_store("config", "network", after);
    assert(strstr(after, EXPECTED_ETH ".proto=dhcp\n"));
    assert(!eth_setup_is_static());
    eth_setup_get_status(status, sizeof(status));
    assert(!strcmp(status, "wire (DHCP)"));
    expect_uci_call("2|set|" EXPECTED_ETH ".hostname=\n");
    expect_uci_call("2|set|" EXPECTED_ETH ".ipaddr=\n");
    expect_uci_call("2|commit|network\n");
    expect_no_uci_call("uci commit");
    expect_uci_call("/etc/init.d/network reload >/dev/null 2>&1\n");
    expect_no_uci_call("restart");

    /* A fixed address need not have a gateway, DNS or a hostname. */
    write_file("config/network", "installed\n");
    write_file("eth.txt", "ip=192.0.2.81\n");
    start(import_eth_cb);
    finish("New Ethernet 192.0.2.81");
    fail_network_reload = true;
    start(reset_eth_cb);
    finish("Ethernet saved. Network restart failed.");
    read_store("config", "network", after);
    assert(strstr(after, EXPECTED_ETH ".proto=dhcp\n"));
    assert(!eth_setup_is_static());
    fail_network_reload = false;

    assert(!unlink("uci-calls"));
    write_file("eth.txt", "hostname=fixture\n");
    start(import_eth_cb);
    finish("Ethernet set to DHCP");
    expect_uci_call("2|set|" EXPECTED_ETH ".proto=dhcp\n");
    expect_uci_call("2|set|" EXPECTED_ETH ".netmask=\n");
    expect_uci_call("2|set|" EXPECTED_ETH ".gateway=\n");
    expect_uci_call("2|set|" EXPECTED_ETH ".dns=\n");

    write_file("wifi.txt", "ssid=Fixture Network\nhostname=Workshop\n");
    start(import_wifi_cb);
    finish("New Wi-Fi Fixture Network");
    expect_rename("Workshop", "3|set|network.wwan.hostname=%s\n");
    start(import_eth_cb);
    finish("Ethernet set to DHCP");
    write_file("wifi.txt", "ssid=Fixture Network\nhostname=Refused\n");
    write_file("eth.txt", "ip=192.0.2.80\nhostname=Refused\n");
    check_failed_save(import_wifi_cb, "network.wifi_save_failed", packages, 4);
    check_failed_save(import_eth_cb, "network.eth_save_failed", eth_packages, 3);
    /* The same without a new name. */
    write_file("wifi.txt", "ssid=Fixture Network\nip=192.0.2.81\nntp=ntp.example\n");
    write_file("eth.txt", "ip=192.0.2.80\nntp=ntp.example\n");
    check_failed_save(import_wifi_cb, "network.wifi_save_failed", packages + 1, 3);
    check_failed_save(import_eth_cb, "network.eth_save_failed", eth_packages + 1, 2);
    write_file("wifi.txt", "ssid=Fixture Network\npassword=Bob's $guest key\ncountry=ca\n");
    write_file("eth.txt", "hostname=fixture\n");

    /* A failed restart after a successful commit is not a pending import. */
    fail_network_restart = true;
    start(import_wifi_cb);
    finish("WiFi saved. Network restart failed.");
    start(import_eth_cb);
    finish("Ethernet saved. Network restart failed.");
    fail_network_restart = false;

    worker_usb_result = NET_USB_CONFIG_NO_FILE;
    start(import_wifi_cb);
    finish("New missing Wi-Fi file");

    /* Every failed read shows its own message, on the touchscreen thread. */
    static const struct { net_usb_config_result_t result; const char *key; } failures[] = {
        {NET_USB_CONFIG_NO_USB, NET_NO_USB_KEY},
        {NET_USB_CONFIG_BUSY, "usb.busy"},
        {NET_USB_CONFIG_INVALID, "network.eth_parse_error"},
        {NET_USB_CONFIG_FAILED, "usb.read_failed"},
    };
    for (size_t i = 0; i < sizeof(failures) / sizeof(*failures); ++i) {
        worker_usb_result = failures[i].result;
        start(import_eth_cb);
        finish(locale_get(failures[i].key));
    }
    worker_usb_result = NET_USB_CONFIG_INVALID;
    start(import_wifi_cb);
    finish(locale_get("network.wifi_parse_error"));
    worker_usb_result = NET_USB_CONFIG_FOUND;

    /* A committed profile can still fail to restart time sync. Exercise
     * both embedded English and a locale without either translation. */
    write_file("wifi.txt", "ssid=Fixture Network\nntp=ntp.example\n");
    write_file("eth.txt", "ntp=ntp.example\n");
    fail_ntp_restart = true;
    start(import_wifi_cb);
    finish("WiFi saved but time sync did not restart. Reboot when idle or fix NTP over SSH.");
    assert(locale_set("en") == 0);
    start(import_eth_cb);
    finish("Ethernet saved but time sync did not restart. Reboot when idle or fix NTP over SSH.");
    fail_ntp_restart = false;

    wifi_switch = (lv_obj_t *)&switch_token;
    start(wifi_switch_cb);
    network_destroy();
    locale_deinit();
    assert(locale_init("fixture") == 0);
    status_label = (lv_obj_t *)&label_token;
    finish("New Wi-Fi off");
    locale_deinit();

    assert(unlink("fixture.json") == 0 && unlink("eth.txt") == 0 && unlink("wifi.txt") == 0);
    for (size_t i = 0; i < 4; i++) {
        char path[32];
        snprintf(path, sizeof(path), "config/%s", packages[i]);
        assert(!unlink(path));
        snprintf(path, sizeof(path), "staged/%s", packages[i]);
        assert(!unlink(path));
    }
    assert(!rmdir("config") && !rmdir("staged"));
    assert(unlink("uci") == 0 && unlink("uci-calls") == 0);
    assert(fchdir(original_directory) == 0 && close(original_directory) == 0);
    assert(rmdir(directory) == 0);
    return 0;
}
