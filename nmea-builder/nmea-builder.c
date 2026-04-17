#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#include <stdbool.h>
#include <signal.h>
#include <errno.h>
#include <pthread.h>
#include <math.h>
#include <time.h>

#include <sys/socket.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>

#define PACKET_TYPE_RAW 0x01
#define PACKET_TYPE_FILTERED 0x02
#define PACKET_SIZE 31

// ---------- Configuration ----------
int LISTEN_PORT = 45555;                 // Порт для прослушивания
char OUT_SERVER_HOST[256] = "127.0.0.1"; // Хост для отправки
int OUT_SERVER_PORT = 45678;             // Порт для отправки
bool ENABLE_OUTPUT = false;              // Отправлять ли данные
int NMEA_SEND_INTERVAL_MS = 1000;        // Интервал отправки NMEA (мс)
char NMEA_PREFIX[16] = "LN";             // Префикс NMEA (по умолчанию LN)

typedef struct
{
    double latitude;
    double longitude;
    float speed;
    int64_t timeL;
    int16_t satellites;
} Coordinates;

typedef struct
{
    int fd;
    struct sockaddr_in addr;
} ClientArgs;

// TCP Client структура
typedef struct
{
    int sock;
    char host[256];
    int port;
    volatile bool running;
    pthread_mutex_t mutex;
    pthread_t thread;
} TcpClient;

// Глобальные переменные
static volatile bool keep_running = true;
static TcpClient g_tcp_client;
static pthread_mutex_t g_coord_mutex = PTHREAD_MUTEX_INITIALIZER;
static Coordinates g_last_coord = {0};
static bool g_has_coord = false;

// Компиляция: gcc nmea-builder.c -o nmea-builder -lpthread -lm

void print_current_config(void)
{
    printf("Current settings:\n");
    printf("  listen_port = %d\n", LISTEN_PORT);
    printf("  out_server_host = %s\n", OUT_SERVER_HOST);
    printf("  out_server_port = %d\n", OUT_SERVER_PORT);
    printf("  enable_output = %s\n", ENABLE_OUTPUT ? "true" : "false");
    printf("  nmea_send_interval_ms = %d\n", NMEA_SEND_INTERVAL_MS);
    printf("  nmea_prefix = %s\n", NMEA_PREFIX);
}

void load_config(void)
{
    FILE *f = fopen("builder.env", "r");
    if (!f)
    {
        printf("Config file 'builder.env' not found. Using default values.\n");
        print_current_config();
        return;
    }

    char line[256];
    while (fgets(line, sizeof(line), f))
    {
        char *trimmed = line;
        while (*trimmed == ' ' || *trimmed == '\t')
            trimmed++;
        if (*trimmed == '#' || *trimmed == '\n' || *trimmed == '\0')
            continue;

        char *colon = strchr(trimmed, ':');
        if (!colon)
            continue;

        *colon = '\0';
        char *key = trimmed;
        char *value = colon + 1;

        while (*value == ' ' || *value == '\t')
            value++;

        char *end = value + strlen(value) - 1;
        while (end > value && (*end == '\n' || *end == ' ' || *end == '\t'))
            *end-- = '\0';

        if (strcmp(key, "listen_port") == 0)
        {
            LISTEN_PORT = atoi(value);
        }
        else if (strcmp(key, "out_server_host") == 0)
        {
            strncpy(OUT_SERVER_HOST, value, sizeof(OUT_SERVER_HOST) - 1);
            OUT_SERVER_HOST[sizeof(OUT_SERVER_HOST) - 1] = '\0';
        }
        else if (strcmp(key, "out_server_port") == 0)
        {
            OUT_SERVER_PORT = atoi(value);
        }
        else if (strcmp(key, "enable_output") == 0)
        {
            if (strcmp(value, "true") == 0 || strcmp(value, "yes") == 0 || strcmp(value, "1") == 0)
            {
                ENABLE_OUTPUT = true;
            }
            else
            {
                ENABLE_OUTPUT = false;
            }
        }
        else if (strcmp(key, "nmea_send_interval_ms") == 0)
        {
            NMEA_SEND_INTERVAL_MS = atoi(value);
        }
        else if (strcmp(key, "nmea_prefix") == 0)
        {
            strncpy(NMEA_PREFIX, value, sizeof(NMEA_PREFIX) - 1);
            NMEA_PREFIX[sizeof(NMEA_PREFIX) - 1] = '\0';
            // Удаляем $ если есть
            if (NMEA_PREFIX[0] == '$')
            {
                memmove(NMEA_PREFIX, NMEA_PREFIX + 1, strlen(NMEA_PREFIX));
            }
        }
    }
    fclose(f);
    printf("Configuration loaded from 'builder.env'\n");
    print_current_config();
}

// ---------- NMEA Формирование ----------
static double format_nmea_latitude(double lat)
{
    double deg = floor(fabs(lat));
    double min = (fabs(lat) - deg) * 60.0;
    return deg * 100.0 + min;
}

static double format_nmea_longitude(double lon)
{
    double deg = floor(fabs(lon));
    double min = (fabs(lon) - deg) * 60.0;
    return deg * 100.0 + min;
}

static char get_north_south(double lat)
{
    return (lat >= 0) ? 'N' : 'S';
}

static char get_east_west(double lon)
{
    return (lon >= 0) ? 'E' : 'W';
}

static void format_time_ms(long long time_ms, char *time_str, size_t size)
{
    long long seconds = time_ms / 1000;
    int millis = time_ms % 1000;
    int hours = (seconds / 3600) % 24;
    int minutes = (seconds / 60) % 60;
    int secs = seconds % 60;
    snprintf(time_str, size, "%02d%02d%02d.%03d", hours, minutes, secs, millis);
}

static void format_date(long long time_ms, char *date_str, size_t size)
{
    // Используем текущую дату (упрощенно)
    time_t t = time(NULL);
    struct tm *tm_info = gmtime(&t);
    snprintf(date_str, size, "%02d%02d%02d",
             tm_info->tm_mday, tm_info->tm_mon + 1, tm_info->tm_year % 100);
}

static char calculate_checksum(const char *sentence)
{
    char checksum = 0;
    const char *p = sentence;
    if (*p == '$')
        p++;
    while (*p && *p != '*')
    {
        checksum ^= *p;
        p++;
    }
    return checksum;
}

static void format_rmc(const Coordinates *coord, char *buffer, size_t size)
{
    char time_str[16], date_str[16];
    format_time_ms(coord->timeL, time_str, sizeof(time_str));
    format_date(coord->timeL, date_str, sizeof(date_str));

    double lat_nmea = format_nmea_latitude(coord->latitude);
    double lon_nmea = format_nmea_longitude(coord->longitude);
    char ns = get_north_south(coord->latitude);
    char ew = get_east_west(coord->longitude);

    double speed_knots = coord->speed * 1.94384; // m/s to knots

    // $PREFIXRMC,time,status,lat,ns,lon,ew,speed,course,date,mag_var,mag_var_dir,mode*CS
    snprintf(buffer, size,
             "$%sRMC,%s,A,%.4f,%c,%.4f,%c,%.1f,%.1f,%s,0.0,E,A",
             NMEA_PREFIX, time_str, lat_nmea, ns, lon_nmea, ew, speed_knots, 0.0, date_str);

    char checksum = calculate_checksum(buffer + 1);
    snprintf(buffer + strlen(buffer), size - strlen(buffer), "*%02X", checksum);
}

static void format_gga(const Coordinates *coord, char *buffer, size_t size)
{
    char time_str[16];
    format_time_ms(coord->timeL, time_str, sizeof(time_str));

    double lat_nmea = format_nmea_latitude(coord->latitude);
    double lon_nmea = format_nmea_longitude(coord->longitude);
    char ns = get_north_south(coord->latitude);
    char ew = get_east_west(coord->longitude);

    int fix_quality = (coord->satellites >= 4) ? 3 : 1;
    if (coord->satellites <= 0)
        fix_quality = 0;

    double altitude = 0.0; // Упрощенно

    // $PREFIXGGA,time,lat,ns,lon,ew,quality,num_sats,hdop,altitude,M,geoid_sep,M,age,diff_station*CS
    snprintf(buffer, size,
             "$%sGGA,%s,%.4f,%c,%.4f,%c,%d,%d,1.0,%.1f,M,0.0,M,,",
             NMEA_PREFIX, time_str, lat_nmea, ns, lon_nmea, ew, fix_quality, coord->satellites, altitude);

    char checksum = calculate_checksum(buffer + 1);
    snprintf(buffer + strlen(buffer), size - strlen(buffer), "*%02X", checksum);
}

static void format_vtg(const Coordinates *coord, char *buffer, size_t size)
{
    double speed_knots = coord->speed * 1.94384;
    double speed_kmh = coord->speed * 3.6;

    // $PREFIXVTG,course,T,course,M,speed,N,speed,K,mode*CS
    snprintf(buffer, size,
             "$%sVTG,%.1f,T,%.1f,M,%.1f,N,%.1f,K,A",
             NMEA_PREFIX, 0.0, 0.0, speed_knots, speed_kmh);

    char checksum = calculate_checksum(buffer + 1);
    snprintf(buffer + strlen(buffer), size - strlen(buffer), "*%02X", checksum);
}

// ---------- TCP Client ----------
static void tcp_client_close_socket(TcpClient *client)
{
    pthread_mutex_lock(&client->mutex);
    if (client->sock >= 0)
    {
        close(client->sock);
        client->sock = -1;
    }
    pthread_mutex_unlock(&client->mutex);
}

static void tcp_client_send(TcpClient *client, const char *data, size_t len)
{
    if (!client || !data || len == 0)
        return;

    pthread_mutex_lock(&client->mutex);
    if (client->sock < 0)
    {
        pthread_mutex_unlock(&client->mutex);
        return;
    }

    ssize_t sent = send(client->sock, data, len, 0);
    if (sent != (ssize_t)len)
    {
        printf("TCP client send error\n");
        close(client->sock);
        client->sock = -1;
    }
    pthread_mutex_unlock(&client->mutex);
}

static void *tcp_client_connector(void *arg)
{
    TcpClient *client = (TcpClient *)arg;
    while (client->running)
    {
        struct addrinfo hints, *res;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        char port_str[16];
        snprintf(port_str, sizeof(port_str), "%d", client->port);
        int err = getaddrinfo(client->host, port_str, &hints, &res);
        if (err != 0)
        {
            printf("TCP client: getaddrinfo error: %s\n", gai_strerror(err));
            sleep(3);
            continue;
        }
        int sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (sock < 0)
        {
            perror("TCP client socket");
            freeaddrinfo(res);
            sleep(3);
            continue;
        }
        if (connect(sock, res->ai_addr, res->ai_addrlen) < 0)
        {
            perror("TCP client connect");
            close(sock);
            freeaddrinfo(res);
            sleep(3);
            continue;
        }
        freeaddrinfo(res);
        pthread_mutex_lock(&client->mutex);
        if (client->sock >= 0)
            close(client->sock);
        client->sock = sock;
        pthread_mutex_unlock(&client->mutex);
        printf("TCP client connected to %s:%d\n", client->host, client->port);

        while (client->running)
        {
            char dummy;
            ssize_t r = recv(client->sock, &dummy, 0, MSG_PEEK);
            if (r < 0 && (errno != EAGAIN && errno != EWOULDBLOCK))
            {
                break;
            }
            sleep(1);
        }
        tcp_client_close_socket(client);
        printf("TCP client disconnected, reconnecting in 3 sec...\n");
        sleep(3);
    }
    return NULL;
}

static void tcp_client_init(TcpClient *client, const char *host, int port)
{
    strncpy(client->host, host, sizeof(client->host) - 1);
    client->host[sizeof(client->host) - 1] = '\0';
    client->port = port;
    client->sock = -1;
    client->running = true;
    pthread_mutex_init(&client->mutex, NULL);
    pthread_create(&client->thread, NULL, tcp_client_connector, client);
}

static void tcp_client_stop(TcpClient *client)
{
    client->running = false;
    pthread_join(client->thread, NULL);
    tcp_client_close_socket(client);
    pthread_mutex_destroy(&client->mutex);
}

// ---------- Отправка NMEA сообщений ----------
static void send_nmea_sentences(const Coordinates *coord)
{
    char nmea_buffer[256];

    // Формируем и отправляем RMC
    format_rmc(coord, nmea_buffer, sizeof(nmea_buffer));
    printf("[NMEA OUT] %s\n", nmea_buffer);
    if (ENABLE_OUTPUT)
    {
        tcp_client_send(&g_tcp_client, nmea_buffer, strlen(nmea_buffer));
        tcp_client_send(&g_tcp_client, "\n", 1);
    }

    // Формируем и отправляем GGA
    format_gga(coord, nmea_buffer, sizeof(nmea_buffer));
    printf("[NMEA OUT] %s\n", nmea_buffer);
    if (ENABLE_OUTPUT)
    {
        tcp_client_send(&g_tcp_client, nmea_buffer, strlen(nmea_buffer));
        tcp_client_send(&g_tcp_client, "\n", 1);
    }

    // Формируем и отправляем VTG
    format_vtg(coord, nmea_buffer, sizeof(nmea_buffer));
    printf("[NMEA OUT] %s\n", nmea_buffer);
    if (ENABLE_OUTPUT)
    {
        tcp_client_send(&g_tcp_client, nmea_buffer, strlen(nmea_buffer));
        tcp_client_send(&g_tcp_client, "\n", 1);
    }
}

// ---------- Таймер для периодической отправки ----------
static void *timer_thread_func(void *arg)
{
    (void)arg;
    struct timespec req, rem;
    req.tv_sec = NMEA_SEND_INTERVAL_MS / 1000;
    req.tv_nsec = (NMEA_SEND_INTERVAL_MS % 1000) * 1000000;

    while (keep_running)
    {
        nanosleep(&req, &rem);

        pthread_mutex_lock(&g_coord_mutex);
        bool has_coord = g_has_coord;
        Coordinates coord = g_last_coord;
        pthread_mutex_unlock(&g_coord_mutex);

        if (has_coord)
        {
            send_nmea_sentences(&coord);
        }
    }
    return NULL;
}

// ---------- Парсинг входящих пакетов ----------
bool parse_packet(const uint8_t *data, uint8_t *packet_type, Coordinates *coord)
{
    if (!data || !packet_type || !coord)
    {
        return false;
    }

    *packet_type = data[0];

    // Чтение little-endian чисел
    uint64_t lat_u = 0, lon_u = 0, time_u = 0;
    uint32_t speed_u = 0;
    uint16_t sat_u = 0;

    for (int i = 0; i < 8; i++)
    {
        lat_u |= (uint64_t)data[1 + i] << (i * 8);
        lon_u |= (uint64_t)data[9 + i] << (i * 8);
        time_u |= (uint64_t)data[21 + i] << (i * 8);
    }

    for (int i = 0; i < 4; i++)
    {
        speed_u |= (uint32_t)data[17 + i] << (i * 8);
    }

    for (int i = 0; i < 2; i++)
    {
        sat_u |= (uint16_t)data[29 + i] << (i * 8);
    }

    memcpy(&coord->latitude, &lat_u, 8);
    memcpy(&coord->longitude, &lon_u, 8);
    memcpy(&coord->speed, &speed_u, 4);
    coord->timeL = (int64_t)time_u;
    coord->satellites = (int16_t)sat_u;

    return true;
}

void *handle_connection(void *arg)
{
    ClientArgs *args = (ClientArgs *)arg;
    int client_fd = args->fd;
    struct sockaddr_in client_addr = args->addr;
    free(args);

    char client_ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &client_addr.sin_addr, client_ip, INET_ADDRSTRLEN);
    printf("[Server] New connection from %s:%d\n", client_ip, ntohs(client_addr.sin_port));

    while (keep_running)
    {
        uint8_t buffer[PACKET_SIZE];
        ssize_t bytes_read = 0;
        size_t total_read = 0;

        // Читаем ровно PACKET_SIZE байт
        while (total_read < PACKET_SIZE)
        {
            bytes_read = read(client_fd, buffer + total_read, PACKET_SIZE - total_read);
            if (bytes_read <= 0)
            {
                if (bytes_read == 0)
                {
                    printf("[Server] Client %s:%d disconnected\n", client_ip, ntohs(client_addr.sin_port));
                }
                else if (errno != EAGAIN && errno != EWOULDBLOCK)
                {
                    perror("[Server] Read error");
                }
                close(client_fd);
                return NULL;
            }
            total_read += bytes_read;
        }

        uint8_t packet_type;
        Coordinates coord;

        if (!parse_packet(buffer, &packet_type, &coord))
        {
            printf("[Server] Parse error\n");
            continue;
        }

        const char *type_str = (packet_type == PACKET_TYPE_FILTERED) ? "FILTERED" : "RAW";

        printf("[%s] Lat: %.6f, Lon: %.6f, Speed: %.2f m/s, Satellites: %d, Time: %lld\n",
               type_str, coord.latitude, coord.longitude, coord.speed, coord.satellites, (long long)coord.timeL);

        // Сохраняем последние координаты
        pthread_mutex_lock(&g_coord_mutex);
        g_last_coord = coord;
        g_has_coord = true;
        pthread_mutex_unlock(&g_coord_mutex);
    }

    close(client_fd);
    return NULL;
}

void sigint_handler(int sig)
{
    (void)sig;
    printf("\nShutting down server...\n");
    keep_running = false;
}

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    signal(SIGINT, sigint_handler);
    signal(SIGTERM, sigint_handler);

    // Загружаем конфигурацию
    load_config();

    // Инициализируем TCP клиент если нужно
    if (ENABLE_OUTPUT)
    {
        tcp_client_init(&g_tcp_client, OUT_SERVER_HOST, OUT_SERVER_PORT);
    }

    // Запускаем таймер для отправки NMEA
    pthread_t timer_thread;
    pthread_create(&timer_thread, NULL, timer_thread_func, NULL);

    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0)
    {
        perror("socket");
        return 1;
    }

    int opt = 1;
    if (setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0)
    {
        perror("setsockopt");
        close(listen_fd);
        return 1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(LISTEN_PORT);

    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
    {
        perror("bind");
        close(listen_fd);
        return 1;
    }

    if (listen(listen_fd, 5) < 0)
    {
        perror("listen");
        close(listen_fd);
        return 1;
    }

    printf("C coordinates receiver listening on port %d\n", LISTEN_PORT);
    printf("NMEA prefix: $%s\n", NMEA_PREFIX);
    printf("NMEA send interval: %d ms\n", NMEA_SEND_INTERVAL_MS);

    if (ENABLE_OUTPUT)
    {
        printf("Output enabled - forwarding NMEA to %s:%d\n", OUT_SERVER_HOST, OUT_SERVER_PORT);
    }
    else
    {
        printf("Output disabled (set enable_output: true in builder.env to enable)\n");
    }

    while (keep_running)
    {
        struct sockaddr_in client_addr;
        socklen_t client_len = sizeof(client_addr);

        int client_fd = accept(listen_fd, (struct sockaddr *)&client_addr, &client_len);
        if (client_fd < 0)
        {
            if (keep_running)
            {
                perror("accept");
            }
            continue;
        }

        ClientArgs *args = malloc(sizeof(ClientArgs));
        if (!args)
        {
            perror("malloc");
            close(client_fd);
            continue;
        }

        args->fd = client_fd;
        args->addr = client_addr;

        pthread_t thread;
        pthread_create(&thread, NULL, handle_connection, args);
        pthread_detach(thread);
    }

    // Остановка
    keep_running = false;
    pthread_join(timer_thread, NULL);

    if (ENABLE_OUTPUT)
    {
        tcp_client_stop(&g_tcp_client);
    }

    close(listen_fd);
    printf("Server stopped\n");
    return 0;
}