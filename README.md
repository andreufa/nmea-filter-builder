# NMEA Processing Pipeline

Система обработки NMEA данных, состоящая из двух сервисов: фильтрации и построения NMEA строк.

## Архитектура

│ ┌─────────────────────────┐  ┌─────────────────────────┐ 
│ │ Источник NMEA данных    │  |    nmea-filter          │ 
│ │ (GPS-приемник/эмулятор) │  │ (C-сервис)              │ 
│ │                         │  │ 
│ │ filter_env.yml:         │  │ filter_env.yml:         │ 
│ │ - in_server_port:12345  │  │ - in_server_port:12345  │ 
│ │ - out_server_port:45678 │  │ - out_server_port:45678 │ 
│ │ - window_size:15        │  │ - window_size:15        │ 
│ │ - max_angle_change:10°  │  │ - max_angle_change:10°  │ 
│ └──────────┬──────────────┘  └──────────┬──────────────┘ 
│ │ NMEA строки (TCP) │ │
│ │ (RMC, GGA, TXT)   │ │
│ │ порт 12345        │ │
│ └──────────────────────┬─────────────────────────────┘ 
│ │ │
│ ▼ │
│ ┌─────────────────────┐            
│ │ LOCALHOST (127.0.0.1)            
│ └─────────────────────┘            
│ │ │
│ │ Бинарные данные (31 байт)        
│ │ type: 0x01 (RAW), 0x02 (FILTERED)
│ │ порт 45678                       
│ ▼                                  
│ ┌─────────────────────┐            
│ │ nmea-builder        │            
│ │ (C-сервис)          │            
│ │                     │            
│ │ builder.env:        │            
│ │ - listen_port:45555 │            
│ │ - out_server_host   │
│ │ - out_server_port   │
│ │ - enable_output     │ 
│ │ - nmea_prefix:LN    │ 
│ │ - send_interval_ms  │
│ └──────────┬──────────┘ 
│ │ │
│ │ NMEA строки (TCP)      
│ │ $LNRMC, $LNGGA, $LNVTG 
│ │ │
│ ▼ │
│ ┌─────────────────────┐ 
│ │ Внешний сервер      │ 
│ │ (если enable)       │ 
│ └─────────────────────┘ 



## Компоненты

### 1. nmea-filter (C-сервис)

**Назначение:** Фильтрация и сглаживание NMEA данных

**Функции:**
- Принимает сырые NMEA строки (RMC, GGA, TXT) на порту 12345
- Парсит и объединяет RMC/GGA сообщения с одинаковым временем
- Применяет скользящий LSQ фильтр (окно 15 точек)
- Применяет векторный фильтр (ограничение угловой скорости)
- Отправляет бинарные пакеты:
  - `0x01` - сырые (объединенные) данные
  - `0x02` - отфильтрованные данные
- Периодически (каждые 1000 мс) выводит отфильтрованные координаты

**Конфигурация:** `filter_env.yml`
```yaml
output_interval_ms: 1000     # Интервал вывода отфильтрованных данных
in_server_port: 12345        # Порт для приема NMEA
out_server_port: 45678       # Порт для отправки бинарных данных
window_size: 15              # Размер окна для LSQ фильтра
max_angle_change_degrees: 10.0  # Макс. изменение угла (град/сек)
Выходной формат: Бинарный (31 байт)
[0] type (0x01/0x02)
[1-8] latitude (double, LE)
[9-16] longitude (double, LE)
[17-20] speed (float, LE)
[21-28] time_ms (int64, LE)
[29-30] satellites (int16, LE)
Компиляция:
gcc nmea-filter.c -o nmea-filter -lm -lpthread
Запуск:
./nmea-filter


### 2. nmea-builder (C-сервис)
Назначение: Преобразование бинарных координат в NMEA строки
Функции:
Принимает бинарные пакеты (31 байт) от nmea-filter
Парсит координаты, скорость, время, количество спутников

Формирует NMEA строки с настраиваемым префиксом:
RMC - время, статус, широта, долгота, скорость
GGA - время, координаты, fix quality, кол-во спутников
VTG - скорость в узлах и км/ч
Выводит сформированные строки в лог

Опционально отправляет NMEA строки на внешний TCP сервер

Конфигурация: builder.env

yaml
listen_port: 45555              # Порт для приема бинарных данных
out_server_host: 127.0.0.1      # Хост для отправки NMEA
out_server_port: 45678          # Порт для отправки NMEA
enable_output: false            # Включить отправку на внешний сервер
nmea_send_interval_ms: 1000     # Интервал отправки NMEA строк
nmea_prefix: LN                 # Префикс NMEA (LN, GP, GL, GA и т.д.)
Выходной формат: NMEA строки
$LNRMC,090449.90,A,6434.8961,N,03945.8115,E,4.15,0.0,020725,0.0,E,A*5B
$LNGGA,090449.90,6434.8961,N,03945.8115,E,1,3,1.0,0.0,M,0.0,M,,*73
$LNVTG,0.0,T,0.0,M,4.2,N,7.6,K,A*5C
Компиляция:
gcc nmea-builder.c -o nmea-builder -lm -lpthread
Запуск:
./nmea-builder
### 3. Источник NMEA данных (любой)

Назначение: Генерация сырых NMEA строк
Варианты:
Реальный GPS-приемник (через последовательный порт)
Эмулятор GPS (программа-генератор)
Симулятор движения
TCP клиент для тестирования

Формат: NMEA 0183
$GPRMC / $LNRMC - минимальные рекомендованные данные
$GPGGA / $LNGGA - данные о местоположении
$GPTXT / $LNTXT - текстовые сообщения

Подключение: TCP клиент → 127.0.0.1:12345

Пример тестового источника (bash):

while true; do
    echo '$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A' | nc 127.0.0.1 12345
    echo '$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47' | nc 127.0.0.1 12345
    sleep 2
done

## Поток данных

Источник NMEA → (TCP, порт 12345) → nmea-filter
Сырые NMEA строки
nmea-filter → (TCP, порт 45678) → nmea-builder
Бинарные пакеты (RAW + FILTERED)
nmea-builder → (логи) → Консоль
Сформированные NMEA строки ($LNRMC, $LNGGA, $LNVTG)
nmea-builder → (TCP, опционально) → Внешний сервер
NMEA строки для дальнейшей обработки

## Быстрый старт

1. Скомпилировать сервисы
# Компиляция nmea-filter
gcc nmea-filter.c -o nmea-filter -lm -lpthread

# Компиляция nmea-builder
gcc nmea-builder.c -o nmea-builder -lm -lpthread
2. Создать конфигурационные файлы
filter_env.yml:
yaml
output_interval_ms: 1000
in_server_port: 12345
out_server_port: 45678
window_size: 15
max_angle_change_degrees: 10.0
builder.env:

yaml
listen_port: 45555
out_server_host: 127.0.0.1
out_server_port: 45678
enable_output: false
nmea_send_interval_ms: 1000
nmea_prefix: LN

3. Запустить сервисы
Терминал 1 - nmea-filter:


./nmea-filter
Терминал 2 - nmea-builder:


./nmea-builder
Терминал 3 - источник данных (тест):

bash
echo '$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A' | nc 127.0.0.1 12345
4. Ожидаемый вывод
nmea-filter:

text
[Raw] Lat: 48.117300, Lon: 11.516700, Speed: 22.40 m/s, Satellites: -1
[Filtered] Lat: 48.117300, Lon: 11.516700, Speed: 22.40 m/s, Satellites: -1
nmea-builder:

text
[RAW] Lat: 48.117300, Lon: 11.516700, Speed: 22.40 m/s, Satellites: -1, Time: 123519000
[NMEA OUT] $LNRMC,123519.000,A,4807.0380,N,1131.0000,E,22.4,0.0,170426,0.0,E,A*5B
[NMEA OUT] $LNGGA,123519.000,4807.0380,N,1131.0000,E,1,0,1.0,0.0,M,0.0,M,,*73
[NMEA OUT] $LNVTG,0.0,T,0.0,M,43.5,N,80.6,K,A*5C
Зависимости
Linux (или другая POSIX-совместимая ОС)

Компилятор GCC

Библиотеки: pthread, math

Утилиты: nc (netcat) для тестирования