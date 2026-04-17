package main

import (
	"bufio"
	"flag"
	"fmt"
	"net"
	"os"
	"strconv"
	"strings"
	"time"
)

const (
	HOST = "127.0.0.1"
	// PORT = "65432"
	PORT = "12345"
)

// NMEARecord представляет запись NMEA с временем
type NMEARecord struct {
	OriginalString string
	TimeUTC        time.Time
	HasValidTime   bool
}

// ParseTimeFromRMC извлекает время из строки RMC
func ParseTimeFromRMC(nmeaString string) (time.Time, bool) {
	if !strings.HasPrefix(nmeaString, "$") {
		return time.Time{}, false
	}

	parts := strings.Split(nmeaString, "*")
	if len(parts) < 2 {
		return time.Time{}, false
	}

	fields := strings.Split(parts[0], ",")
	if len(fields) < 2 || fields[1] == "" || len(fields[1]) < 6 {
		return time.Time{}, false
	}

	timeStr := fields[1]
	hours, err := strconv.Atoi(timeStr[0:2])
	if err != nil {
		return time.Time{}, false
	}

	minutes, err := strconv.Atoi(timeStr[2:4])
	if err != nil {
		return time.Time{}, false
	}

	seconds, err := strconv.Atoi(timeStr[4:6])
	if err != nil {
		return time.Time{}, false
	}

	var nanoseconds int
	if len(timeStr) > 7 {
		msStr := timeStr[7:]
		if len(msStr) > 9 {
			msStr = msStr[:9]
		}
		ms, err := strconv.Atoi(msStr)
		if err == nil {
			for i := len(msStr); i < 9; i++ {
				ms *= 10
			}
			nanoseconds = ms
		}
	}

	now := time.Now()
	return time.Date(now.Year(), now.Month(), now.Day(), hours, minutes, seconds, nanoseconds, time.UTC), true
}

// ReadNMEARecords читает NMEA записи из файла
func ReadNMEARecords(filename string) ([]NMEARecord, error) {
	file, err := os.Open(filename)
	if err != nil {
		return nil, fmt.Errorf("ошибка открытия файла %s: %v", filename, err)
	}
	defer file.Close()

	var records []NMEARecord
	scanner := bufio.NewScanner(file)
	lineNumber := 0

	for scanner.Scan() {
		lineNumber++
		line := strings.TrimSpace(scanner.Text())
		if line == "" {
			continue
		}

		timeUTC, hasTime := ParseTimeFromRMC(line)

		records = append(records, NMEARecord{
			OriginalString: line,
			TimeUTC:        timeUTC,
			HasValidTime:   hasTime,
		})
	}

	if err := scanner.Err(); err != nil {
		return nil, fmt.Errorf("ошибка чтения файла %s: %v", filename, err)
	}

	return records, nil
}

// SendRecordsWithTiming отправляет записи с учетом временных интервалов
func SendRecordsWithTiming(conn net.Conn, records []NMEARecord, limit int) error {
	if len(records) == 0 {
		return fmt.Errorf("нет записей для отправки")
	}

	// Определяем количество записей для отправки
	sendCount := len(records)
	if limit > 0 && limit < sendCount {
		sendCount = limit
		fmt.Printf("Ограничение: отправка только первых %d строк из %d\n", limit, len(records))
	}

	recordsToSend := records[:sendCount]
	writer := bufio.NewWriter(conn)

	// Отправляем первую строку сразу
	firstRecord := recordsToSend[0]
	fmt.Printf("Отправка первой строки: %s\n", firstRecord.OriginalString)

	_, err := writer.WriteString(firstRecord.OriginalString + "\n")
	if err != nil {
		return fmt.Errorf("ошибка отправки первой строки: %v", err)
	}
	writer.Flush()

	lastSentTime := firstRecord.TimeUTC
	sentCount := 1

	// Отправляем остальные строки с интервалами
	for i := 1; i < len(recordsToSend); i++ {
		currentRecord := recordsToSend[i]

		if !currentRecord.HasValidTime || !lastSentTime.IsZero() {
			// Используем фиксированный интервал если нет валидного времени
			var delay time.Duration

			if currentRecord.HasValidTime && !lastSentTime.IsZero() {
				// Вычисляем разницу во времени между текущей и предыдущей строкой
				delay = currentRecord.TimeUTC.Sub(lastSentTime)
				if delay < 0 {
					delay = 1 * time.Second // минимальная задержка если время идет назад
				}
			} else {
				delay = 1 * time.Second // фиксированная задержка по умолчанию
			}

			fmt.Printf("Ожидание %v перед отправкой следующей строки...\n", delay)
			time.Sleep(delay)
		}

		// Отправляем текущую строку
		fmt.Printf("Отправка строки %d: %s\n", i+1, currentRecord.OriginalString)

		_, err := writer.WriteString(currentRecord.OriginalString + "\n")
		if err != nil {
			return fmt.Errorf("ошибка отправки строки %d: %v", i+1, err)
		}
		writer.Flush()

		if currentRecord.HasValidTime {
			lastSentTime = currentRecord.TimeUTC
		}
		sentCount++
	}

	fmt.Printf("Успешно отправлено %d строк\n", sentCount)
	return nil
}

// ConnectWithRetry пытается подключиться к серверу с повторными попытками
func ConnectWithRetry(host, port string, timeout time.Duration, retryInterval time.Duration) (net.Conn, error) {
	address := net.JoinHostPort(host, port)
	startTime := time.Now()
	attempt := 1

	fmt.Printf("Попытка подключения к %s...\n", address)

	for {
		conn, err := net.DialTimeout("tcp", address, timeout)
		if err == nil {
			fmt.Printf("Успешное подключение с %d попытки!\n", attempt)
			return conn, nil
		}

		if time.Since(startTime) >= timeout {
			return nil, fmt.Errorf("не удалось подключиться за %v: %v", timeout, err)
		}

		fmt.Printf("Попытка %d не удалась: %v\n", attempt, err)
		fmt.Printf("Следующая попытка через %v...\n", retryInterval)

		time.Sleep(retryInterval)
		attempt++
	}
}

func main() {
	// Определяем флаги командной строки
	var (
		filename = flag.String("file", "cmplx_time.nmea", "Путь к файлу с NMEA данными")
		limit    = flag.Int("limit", 0, "Ограничение количества отправляемых строк (0 - отправить все)")
		host     = flag.String("host", HOST, "Хост для подключения")
		port     = flag.String("port", PORT, "Порт для подключения")
	)
	flag.Parse()

	// Читаем записи из файла
	fmt.Printf("Чтение файла %s...\n", *filename)
	records, err := ReadNMEARecords(*filename)
	if err != nil {
		fmt.Printf("Ошибка чтения файла: %v\n", err)
		return
	}
	fmt.Printf("Прочитано %d записей\n", len(records))

	// Подключаемся к серверу
	conn, err := ConnectWithRetry(*host, *port, 10*time.Second, 1*time.Second)
	if err != nil {
		fmt.Printf("Ошибка подключения: %v\n", err)
		return
	}
	defer conn.Close()

	fmt.Println("Соединение установлено, начинаем отправку данных...")

	// Отправляем записи с учетом временных интервалов
	err = SendRecordsWithTiming(conn, records, *limit)
	if err != nil {
		fmt.Printf("Ошибка отправки данных: %v\n", err)
		return
	}

	fmt.Println("Все данные успешно отправлены!")
}