#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#include <stdbool.h>
#include <math.h>
#include <signal.h>
#include <errno.h>
#include <time.h>

#include <sys/socket.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <pthread.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Копиляция gcc nmea-filter.c -o nmea-filter -lm -lpthread

// ---------- Configuration ----------
long OUTPUT_INTERVAL_MS = 1000;
int IN_SERVER_PORT = 12345;
int OUT_SERVER_PORT = 45678;
int WINDOW_SIZE = 15;
double MAX_ANGLE_CHANGE_DEGREES = 10.0;

// ---------- Data structures ----------
enum TypeNmea
{
    TYPE_RMC,
    TYPE_GGA,
    TYPE_TXT
};

typedef struct
{
    double latitude;
    double longitude;
    double speed;
    long long timeL;
    bool isValidData;
    int satelliteInSolution;
    double altitudeSeaLevel;
} Coordinates;

typedef struct
{
    enum TypeNmea type;
    Coordinates coord;
} NmeaWithType;

// Forward declarations
typedef struct SlidingLSF SlidingLSF;
typedef struct VectorFilter VectorFilter;
typedef struct TcpClient TcpClient;
typedef struct NmeaServer NmeaServer;
typedef struct NmeaMerger NmeaMerger;
typedef struct TimerContext TimerContext;
typedef struct ClientThreadArgs ClientThreadArgs;

// ---------- Helper functions for config ----------
void print_current_config(void)
{
    printf("Current settings:\n");
    printf("  output_interval_ms = %ld\n", OUTPUT_INTERVAL_MS);
    printf("  in_server_port = %d\n", IN_SERVER_PORT);
    printf("  out_server_port = %d\n", OUT_SERVER_PORT);
    printf("  window_size = %d\n", WINDOW_SIZE);
    printf("  max_angle_change_degrees = %.1f\n", MAX_ANGLE_CHANGE_DEGREES);
}

void load_config(void)
{
    FILE *f = fopen("filter_env.yml", "r");
    if (!f)
    {
        printf("Config file 'filter_env.yml' not found. Using default values.\n");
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
        if (strcmp(key, "output_interval_ms") == 0)
        {
            OUTPUT_INTERVAL_MS = atol(value);
        }
        else if (strcmp(key, "in_server_port") == 0)
        {
            IN_SERVER_PORT = atoi(value);
        }
        else if (strcmp(key, "out_server_port") == 0)
        {
            OUT_SERVER_PORT = atoi(value);
        }
        else if (strcmp(key, "window_size") == 0)
        {
            WINDOW_SIZE = atoi(value);
        }
        else if (strcmp(key, "max_angle_change_degrees") == 0)
        {
            MAX_ANGLE_CHANGE_DEGREES = atof(value);
        }
    }
    fclose(f);
    printf("Configuration loaded from 'filter_env.yml'\n");
    print_current_config();
}

// ---------- NMEA parsing ----------
static double parse_latitude(const char *lat_str)
{
    if (strlen(lat_str) < 4)
        return 0.0;
    double degrees = strtod(lat_str, NULL) / 100.0;
    double minutes = fmod(strtod(lat_str, NULL), 100.0);
    return degrees + minutes / 60.0;
}

static double parse_longitude(const char *lon_str)
{
    if (strlen(lon_str) < 5)
        return 0.0;
    double degrees = strtod(lon_str, NULL) / 100.0;
    double minutes = fmod(strtod(lon_str, NULL), 100.0);
    return degrees + minutes / 60.0;
}

static long long parse_time_to_millis(const char *time_str)
{
    char *dot = strchr(time_str, '.');
    char hms[7] = {0};
    int millis = 0;
    if (dot)
    {
        strncpy(hms, time_str, dot - time_str);
        char *millis_str = dot + 1;
        millis = atoi(millis_str);
        if (strlen(millis_str) == 1)
            millis *= 100;
        else if (strlen(millis_str) == 2)
            millis *= 10;
    }
    else
    {
        strncpy(hms, time_str, 6);
    }
    int hours = (hms[0] - '0') * 10 + (hms[1] - '0');
    int minutes = (hms[2] - '0') * 10 + (hms[3] - '0');
    int seconds = (hms[4] - '0') * 10 + (hms[5] - '0');
    return ((hours * 3600LL + minutes * 60LL + seconds) * 1000LL) + millis;
}

static bool parse_rmc(const char **parts, int count, Coordinates *coord)
{
    printf("[DEBUG RMC] Count: %d\n", count);
    for (int i = 0; i < count && i < 10; i++)
    {
        printf("[DEBUG RMC] parts[%d]: %s\n", i, parts[i]);
    }

    if (count < 10)
    {
        printf("[DEBUG RMC] Too few parts: %d\n", count);
        return false;
    }

    coord->latitude = parse_latitude(parts[3]);
    coord->longitude = parse_longitude(parts[5]);
    coord->speed = atof(parts[7]);
    coord->timeL = parse_time_to_millis(parts[1]);
    coord->isValidData = (parts[2][0] == 'A');
    coord->satelliteInSolution = -1;
    coord->altitudeSeaLevel = 0.0;

    printf("[DEBUG RMC] Lat: %f, Lon: %f, Speed: %f, Time: %lld, Valid: %d\n",
           coord->latitude, coord->longitude, coord->speed, coord->timeL, coord->isValidData);

    return true;
}

static bool parse_gga(const char **parts, int count, Coordinates *coord)
{
    printf("[DEBUG GGA] Count: %d\n", count);
    for (int i = 0; i < count && i < 12; i++)
    {
        printf("[DEBUG GGA] parts[%d]: %s\n", i, parts[i]);
    }

    if (count < 10)
    {
        printf("[DEBUG GGA] Too few parts: %d\n", count);
        return false;
    }

    int fixQuality = atoi(parts[6]);
    coord->latitude = parse_latitude(parts[2]);
    coord->longitude = parse_longitude(parts[4]);
    coord->speed = -1.0;
    coord->timeL = parse_time_to_millis(parts[1]);
    coord->isValidData = (fixQuality > 0);
    coord->satelliteInSolution = atoi(parts[7]);
    coord->altitudeSeaLevel = atof(parts[9]);

    printf("[DEBUG GGA] Lat: %f, Lon: %f, Time: %lld, Fix: %d, Satellites: %d, Alt: %f\n",
           coord->latitude, coord->longitude, coord->timeL, fixQuality,
           coord->satelliteInSolution, coord->altitudeSeaLevel);

    return true;
}

static bool parse_nmea_line(const char *line, NmeaWithType *result)
{
    printf("[DEBUG parse_nmea_line] Input: %s\n", line);

    if (line[0] != '$')
    {
        printf("[DEBUG parse_nmea_line] Not starting with $\n");
        return false;
    }

    const char *parts[20];
    int count = 0;
    char *copy = strdup(line);
    char *token = strtok(copy, ",");
    while (token && count < 20)
    {
        parts[count++] = token;
        token = strtok(NULL, ",");
    }

    printf("[DEBUG parse_nmea_line] Count=%d, First part: %s\n", count, parts[0]);

    if (count == 0)
    {
        free(copy);
        return false;
    }

    const char *type_str = parts[0];
    printf("[DEBUG parse_nmea_line] type_str: %s\n", type_str);
    printf("[DEBUG parse_nmea_line] strstr RMC: %d\n", strstr(type_str, "RMC") != NULL);
    printf("[DEBUG parse_nmea_line] strstr GGA: %d\n", strstr(type_str, "GGA") != NULL);

    if (strstr(type_str, "RMC"))
    {
        printf("[DEBUG parse_nmea_line] Found RMC, calling parse_rmc\n");
        result->type = TYPE_RMC;
        bool ret = parse_rmc(parts, count, &result->coord);
        printf("[DEBUG parse_nmea_line] parse_rmc returned: %d\n", ret);
        free(copy);
        return ret;
    }
    else if (strstr(type_str, "GGA"))
    {
        printf("[DEBUG parse_nmea_line] Found GGA, calling parse_gga\n");
        result->type = TYPE_GGA;
        bool ret = parse_gga(parts, count, &result->coord);
        printf("[DEBUG parse_nmea_line] parse_gga returned: %d\n", ret);
        free(copy);
        return ret;
    }

    printf("[DEBUG parse_nmea_line] No match for RMC or GGA\n");
    free(copy);
    return false;
}
// ---------- Merger ----------
struct NmeaMerger
{
    NmeaWithType pending;
    bool has_pending;
    pthread_mutex_t mutex;
    void (*on_merged)(Coordinates);
};

static void merger_init(NmeaMerger *merger, void (*cb)(Coordinates))
{
    merger->has_pending = false;
    merger->on_merged = cb;
    pthread_mutex_init(&merger->mutex, NULL);
}

static void merger_free(NmeaMerger *merger)
{
    pthread_mutex_destroy(&merger->mutex);
}

static void merger_process_line(NmeaMerger *merger, const char *line)
{
    printf("[DEBUG 1] Entering merger_process_line\n");
    printf("[DEBUG 2] Line: %s\n", line);

    NmeaWithType nwt;
    bool parsed = parse_nmea_line(line, &nwt);
    printf("[DEBUG 3] Parse result: %d\n", parsed);

    if (!parsed)
    {
        printf("[DEBUG 4] Parse failed\n");
        return;
    }

    if (nwt.type == TYPE_TXT)
        return;
    pthread_mutex_lock(&merger->mutex);
    if (!merger->has_pending)
    {
        merger->pending = nwt;
        merger->has_pending = true;
        pthread_mutex_unlock(&merger->mutex);
        return;
    }
    NmeaWithType *pending = &merger->pending;
    if (pending->coord.timeL == nwt.coord.timeL && pending->type != nwt.type)
    {
        Coordinates gga, rmc;
        if (pending->type == TYPE_GGA)
        {
            gga = pending->coord;
            rmc = nwt.coord;
        }
        else
        {
            gga = nwt.coord;
            rmc = pending->coord;
        }
        Coordinates merged;
        merged.latitude = gga.latitude;
        merged.longitude = gga.longitude;
        merged.speed = (rmc.speed >= 0) ? rmc.speed : gga.speed;
        merged.timeL = gga.timeL;
        merged.isValidData = gga.isValidData || rmc.isValidData;
        merged.satelliteInSolution = (gga.satelliteInSolution > rmc.satelliteInSolution) ? gga.satelliteInSolution : rmc.satelliteInSolution;
        merged.altitudeSeaLevel = gga.altitudeSeaLevel;
        merger->has_pending = false;
        pthread_mutex_unlock(&merger->mutex);
        merger->on_merged(merged);
    }
    else
    {
        merger->pending = nwt;
        pthread_mutex_unlock(&merger->mutex);
    }
}

// ---------- Sliding Least Squares Filter ----------
struct SlidingLSF
{
    int window_size;
    long long *times;
    double *lats;
    double *lons;
    int size;
    pthread_mutex_t mutex;
};

static void lsf_init(SlidingLSF *lsf, int window_size)
{
    lsf->window_size = window_size;
    lsf->times = malloc(window_size * sizeof(long long));
    lsf->lats = malloc(window_size * sizeof(double));
    lsf->lons = malloc(window_size * sizeof(double));
    lsf->size = 0;
    pthread_mutex_init(&lsf->mutex, NULL);
}

static void lsf_free(SlidingLSF *lsf)
{
    free(lsf->times);
    free(lsf->lats);
    free(lsf->lons);
    pthread_mutex_destroy(&lsf->mutex);
}

static double linear_fit(double *x, double *y, int n, double x_last)
{
    double sumX = 0, sumY = 0, sumXY = 0, sumX2 = 0;
    for (int i = 0; i < n; i++)
    {
        sumX += x[i];
        sumY += y[i];
        sumXY += x[i] * y[i];
        sumX2 += x[i] * x[i];
    }
    double denom = n * sumX2 - sumX * sumX;
    if (fabs(denom) < 1e-9)
        return y[n - 1];
    double b = (n * sumXY - sumX * sumY) / denom;
    double a = (sumY - b * sumX) / n;
    return a + b * x_last;
}

static void lsf_add_measurement(SlidingLSF *lsf, long long time_ms, double lat, double lon, double *out_lat, double *out_lon)
{
    pthread_mutex_lock(&lsf->mutex);
    if (lsf->size == lsf->window_size)
    {
        memmove(lsf->times, lsf->times + 1, (lsf->size - 1) * sizeof(long long));
        memmove(lsf->lats, lsf->lats + 1, (lsf->size - 1) * sizeof(double));
        memmove(lsf->lons, lsf->lons + 1, (lsf->size - 1) * sizeof(double));
        lsf->size--;
    }
    lsf->times[lsf->size] = time_ms;
    lsf->lats[lsf->size] = lat;
    lsf->lons[lsf->size] = lon;
    lsf->size++;
    if (lsf->size < 3)
    {
        *out_lat = lat;
        *out_lon = lon;
        pthread_mutex_unlock(&lsf->mutex);
        return;
    }
    long long t0 = lsf->times[0];
    double *rel_sec = malloc(lsf->size * sizeof(double));
    for (int i = 0; i < lsf->size; i++)
    {
        rel_sec[i] = (lsf->times[i] - t0) / 1000.0;
    }
    *out_lat = linear_fit(rel_sec, lsf->lats, lsf->size, rel_sec[lsf->size - 1]);
    *out_lon = linear_fit(rel_sec, lsf->lons, lsf->size, rel_sec[lsf->size - 1]);
    free(rel_sec);
    pthread_mutex_unlock(&lsf->mutex);
}

// ---------- Vector Aware Filter ----------
struct VectorFilter
{
    SlidingLSF *base_filter;
    double max_angle_deg;
    double last_lat, last_lon;
    long long last_time;
    bool has_last;
    double speedX, speedY;
    pthread_mutex_t mutex;
};

static void vector_filter_init(VectorFilter *vf, SlidingLSF *base, double max_deg)
{
    vf->base_filter = base;
    vf->max_angle_deg = max_deg;
    vf->has_last = false;
    vf->speedX = vf->speedY = 0.0;
    pthread_mutex_init(&vf->mutex, NULL);
}

static void vector_filter_free(VectorFilter *vf)
{
    pthread_mutex_destroy(&vf->mutex);
}

static double delta_lat_to_meters(double lat1, double lat2)
{
    return (lat2 - lat1) * 111320.0;
}

static double delta_lon_to_meters(double lat, double lon1, double lon2)
{
    double meters_per_deg = 111320.0 * cos(lat * M_PI / 180.0);
    return (lon2 - lon1) * meters_per_deg;
}

static double meters_to_delta_lat(double meters)
{
    return meters / 111320.0;
}

static double meters_to_delta_lon(double lat, double meters)
{
    double meters_per_deg = 111320.0 * cos(lat * M_PI / 180.0);
    return meters / meters_per_deg;
}

static void vector_filter_add(VectorFilter *vf, long long time_ms, double lat, double lon, double *out_lat, double *out_lon)
{
    double smoothed_lat, smoothed_lon;
    lsf_add_measurement(vf->base_filter, time_ms, lat, lon, &smoothed_lat, &smoothed_lon);
    pthread_mutex_lock(&vf->mutex);
    if (!vf->has_last)
    {
        vf->last_lat = smoothed_lat;
        vf->last_lon = smoothed_lon;
        vf->last_time = time_ms;
        vf->has_last = true;
        *out_lat = smoothed_lat;
        *out_lon = smoothed_lon;
        pthread_mutex_unlock(&vf->mutex);
        return;
    }
    double dt = (time_ms - vf->last_time) / 1000.0;
    if (dt <= 0.0)
    {
        *out_lat = smoothed_lat;
        *out_lon = smoothed_lon;
        pthread_mutex_unlock(&vf->mutex);
        return;
    }
    double deltaX = delta_lat_to_meters(vf->last_lat, smoothed_lat);
    double deltaY = delta_lon_to_meters((vf->last_lat + smoothed_lat) / 2.0, vf->last_lon, smoothed_lon);
    double new_speedX = deltaX / dt;
    double new_speedY = deltaY / dt;
    double new_angle = atan2(new_speedY, new_speedX);
    double prev_angle = atan2(vf->speedY, vf->speedX);
    double angle_diff = new_angle - prev_angle;
    angle_diff = atan2(sin(angle_diff), cos(angle_diff));
    double max_angle_rad = (vf->max_angle_deg * M_PI / 180.0) * dt;
    double final_lat, final_lon;
    if (fabs(angle_diff) <= max_angle_rad)
    {
        final_lat = smoothed_lat;
        final_lon = smoothed_lon;
    }
    else
    {
        double pred_lat = vf->last_lat + meters_to_delta_lat(vf->speedX * dt);
        double pred_lon = vf->last_lon + meters_to_delta_lon(vf->last_lat, vf->speedY * dt);
        final_lat = (smoothed_lat + pred_lat) / 2.0;
        final_lon = (smoothed_lon + pred_lon) / 2.0;
    }
    double final_deltaX = delta_lat_to_meters(vf->last_lat, final_lat);
    double final_deltaY = delta_lon_to_meters((vf->last_lat + final_lat) / 2.0, vf->last_lon, final_lon);
    vf->speedX = final_deltaX / dt;
    vf->speedY = final_deltaY / dt;
    vf->last_lat = final_lat;
    vf->last_lon = final_lon;
    vf->last_time = time_ms;
    *out_lat = final_lat;
    *out_lon = final_lon;
    pthread_mutex_unlock(&vf->mutex);
}

// ---------- TCP Client (binary sender) ----------
struct TcpClient
{
    int sock;
    char *host;
    int port;
    volatile bool running;
    pthread_mutex_t mutex;
    pthread_t thread;
};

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
    client->host = strdup(host);
    client->port = port;
    client->sock = -1;
    client->running = true;
    pthread_mutex_init(&client->mutex, NULL);
    pthread_create(&client->thread, NULL, tcp_client_connector, client);
}

static void tcp_client_send_packet(TcpClient *client, uint8_t type, const Coordinates *coord)
{
    pthread_mutex_lock(&client->mutex);
    if (client->sock < 0)
    {
        pthread_mutex_unlock(&client->mutex);
        return;
    }
    uint8_t buffer[31];
    buffer[0] = type;
    uint64_t lat_u;
    memcpy(&lat_u, &coord->latitude, 8);
    for (int i = 0; i < 8; i++)
        buffer[1 + i] = (lat_u >> (i * 8)) & 0xFF;
    uint64_t lon_u;
    memcpy(&lon_u, &coord->longitude, 8);
    for (int i = 0; i < 8; i++)
        buffer[9 + i] = (lon_u >> (i * 8)) & 0xFF;
    uint32_t speed_u;
    float speed_f = (float)coord->speed;
    memcpy(&speed_u, &speed_f, 4);
    for (int i = 0; i < 4; i++)
        buffer[17 + i] = (speed_u >> (i * 8)) & 0xFF;
    uint64_t time_u = (uint64_t)coord->timeL;
    for (int i = 0; i < 8; i++)
        buffer[21 + i] = (time_u >> (i * 8)) & 0xFF;
    uint16_t sat_u = (uint16_t)coord->satelliteInSolution;
    buffer[29] = sat_u & 0xFF;
    buffer[30] = (sat_u >> 8) & 0xFF;
    ssize_t sent = send(client->sock, buffer, 31, 0);
    if (sent != 31)
    {
        printf("TCP client send error\n");
        close(client->sock);
        client->sock = -1;
    }
    pthread_mutex_unlock(&client->mutex);
}

static void tcp_client_stop(TcpClient *client)
{
    client->running = false;
    pthread_join(client->thread, NULL);
    tcp_client_close_socket(client);
    pthread_mutex_destroy(&client->mutex);
    free(client->host);
}

// ---------- NMEA Server ----------
struct NmeaServer
{
    int port;
    volatile bool running;
    pthread_t accept_thread;
    void (*on_merged)(Coordinates);
};

struct ClientThreadArgs
{
    int fd;
    NmeaMerger *merger;
    volatile bool *running;
};

static void *client_handler(void *arg)
{
    ClientThreadArgs *a = (ClientThreadArgs *)arg;
    FILE *stream = fdopen(a->fd, "r");
    if (!stream)
    {
        close(a->fd);
        merger_free(a->merger);
        free(a->merger);
        free(a);
        return NULL;
    }
    char *line = NULL;
    size_t len = 0;
    while (*(a->running) && getline(&line, &len, stream) != -1)
    {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = '\0';
        merger_process_line(a->merger, line);
    }
    free(line);
    fclose(stream);
    close(a->fd);
    merger_free(a->merger);
    free(a->merger);
    free(a);
    printf("Client disconnected\n");
    return NULL;
}

static void *nmea_server_accept_loop(void *arg)
{
    NmeaServer *server = (NmeaServer *)arg;
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0)
    {
        perror("socket");
        return NULL;
    }
    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(server->port);
    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
    {
        perror("bind");
        close(listen_fd);
        return NULL;
    }
    if (listen(listen_fd, 5) < 0)
    {
        perror("listen");
        close(listen_fd);
        return NULL;
    }
    printf("NMEA server started on port %d\n", server->port);
    while (server->running)
    {
        struct sockaddr_in client_addr;
        socklen_t len = sizeof(client_addr);
        int client_fd = accept(listen_fd, (struct sockaddr *)&client_addr, &len);
        if (client_fd < 0)
        {
            if (server->running)
                perror("accept");
            continue;
        }
        printf("Client connected: %s\n", inet_ntoa(client_addr.sin_addr));

        pthread_t client_thread;
        NmeaMerger *merger = malloc(sizeof(NmeaMerger));
        merger_init(merger, server->on_merged);

        ClientThreadArgs *thread_arg = malloc(sizeof(ClientThreadArgs));
        thread_arg->fd = client_fd;
        thread_arg->merger = merger;
        thread_arg->running = &server->running;

        pthread_create(&client_thread, NULL, client_handler, thread_arg);
        pthread_detach(client_thread);
    }
    close(listen_fd);
    return NULL;
}

static void nmea_server_start(NmeaServer *server, int port, void (*cb)(Coordinates))
{
    server->port = port;
    server->running = true;
    server->on_merged = cb;
    pthread_create(&server->accept_thread, NULL, nmea_server_accept_loop, server);
}

static void nmea_server_stop(NmeaServer *server)
{
    server->running = false;
    pthread_join(server->accept_thread, NULL);
}

// ---------- Timer Thread ----------
struct TimerContext
{
    long interval_ms;
    pthread_mutex_t *coord_lock;
    Coordinates *last_filtered;
    TcpClient *tcp_client;
    volatile bool running;
    pthread_t thread;
};

static void *timer_thread_func(void *arg)
{
    TimerContext *ctx = (TimerContext *)arg;
    struct timespec req, rem;
    req.tv_sec = ctx->interval_ms / 1000;
    req.tv_nsec = (ctx->interval_ms % 1000) * 1000000;
    while (ctx->running)
    {
        nanosleep(&req, &rem);
        pthread_mutex_lock(ctx->coord_lock);
        Coordinates filtered = *ctx->last_filtered;
        bool has = (filtered.timeL != 0);
        pthread_mutex_unlock(ctx->coord_lock);
        if (has)
        {
            printf("[Filtered] Lat: %.6f, Lon: %.6f, Speed: %.2f m/s, Satellites: %d\n",
                   filtered.latitude, filtered.longitude, filtered.speed, filtered.satelliteInSolution);
            tcp_client_send_packet(ctx->tcp_client, 0x02, &filtered);
        }
        else
        {
            printf("[Filtered] Waiting for data...\n");
        }
    }
    return NULL;
}

// ---------- Global variables for callbacks ----------
static TcpClient *g_tcp_client = NULL;
static pthread_mutex_t *g_coord_lock = NULL;
static Coordinates *g_last_filtered = NULL;
static VectorFilter *g_vf = NULL;

static void on_merged_callback(Coordinates merged)
{
    printf("[Raw] Lat: %.6f, Lon: %.6f, Speed: %.2f m/s, Satellites: %d\n",
           merged.latitude, merged.longitude, merged.speed, merged.satelliteInSolution);
    tcp_client_send_packet(g_tcp_client, 0x01, &merged);
    double filtered_lat, filtered_lon;
    vector_filter_add(g_vf, merged.timeL, merged.latitude, merged.longitude, &filtered_lat, &filtered_lon);
    Coordinates filtered = merged;
    filtered.latitude = filtered_lat;
    filtered.longitude = filtered_lon;
    pthread_mutex_lock(g_coord_lock);
    *g_last_filtered = filtered;
    pthread_mutex_unlock(g_coord_lock);
}

// ---------- Main ----------
static volatile int keep_running = 1;
void sigint_handler(int sig)
{
    (void)sig;
    keep_running = 0;
}

int main(void)
{
    signal(SIGINT, sigint_handler);
    load_config();

    SlidingLSF lsf;
    lsf_init(&lsf, WINDOW_SIZE);
    VectorFilter vf;
    vector_filter_init(&vf, &lsf, MAX_ANGLE_CHANGE_DEGREES);

    TcpClient tcp_client;
    tcp_client_init(&tcp_client, "127.0.0.1", OUT_SERVER_PORT);

    pthread_mutex_t coord_lock = PTHREAD_MUTEX_INITIALIZER;
    Coordinates last_filtered = {0};

    g_tcp_client = &tcp_client;
    g_coord_lock = &coord_lock;
    g_last_filtered = &last_filtered;
    g_vf = &vf;

    TimerContext timer_ctx = {
        .interval_ms = OUTPUT_INTERVAL_MS,
        .coord_lock = &coord_lock,
        .last_filtered = &last_filtered,
        .tcp_client = &tcp_client,
        .running = true};
    pthread_create(&timer_ctx.thread, NULL, timer_thread_func, &timer_ctx);

    NmeaServer server;
    nmea_server_start(&server, IN_SERVER_PORT, on_merged_callback);

    while (keep_running)
    {
        sleep(1);
    }

    printf("Shutting down...\n");
    timer_ctx.running = false;
    pthread_join(timer_ctx.thread, NULL);
    nmea_server_stop(&server);
    tcp_client_stop(&tcp_client);
    vector_filter_free(&vf);
    lsf_free(&lsf);
    pthread_mutex_destroy(&coord_lock);

    g_tcp_client = NULL;
    g_coord_lock = NULL;
    g_last_filtered = NULL;
    g_vf = NULL;

    return 0;
}