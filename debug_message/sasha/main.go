package main

import (
	"bufio"
	"flag"
	"fmt"
	"net"
	"os"
	"time"
)

const (
	RECONNECT_ATTEMPTS = 15
	RECONNECT_DELAY    = 100 * time.Millisecond
)

func main() {
	// Определяем флаги командной строки
	var (
		host     string
		port     string
		delay    int
		showHelp bool
	)

	flag.StringVar(&host, "host", "127.0.0.1", "Server host address")
	flag.StringVar(&host, "h", "127.0.0.1", "Server host address (shorthand)")
	flag.StringVar(&port, "port", "9000", "Server port")
	flag.StringVar(&port, "p", "9000", "Server port (shorthand)")
	flag.IntVar(&delay, "delay", 100, "Delay between messages in milliseconds")
	flag.IntVar(&delay, "d", 100, "Delay between messages in milliseconds (shorthand)")
	flag.BoolVar(&showHelp, "help", false, "Show help message")
	flag.BoolVar(&showHelp, "?", false, "Show help message")

	flag.Parse()

	// Показываем help если запрошено
	if showHelp {
		printHelp()
		return
	}

	// Выводим параметры запуска
	fmt.Printf("Host: %s\n", host)
	fmt.Printf("Port: %s\n", port)
	fmt.Printf("Delay: %d ms\n", delay)

	file, err := os.Open("test.txt")
	if err != nil {
		fmt.Printf("Error opening file: %v\n", err)
		return
	}
	defer file.Close()

	var conn net.Conn
	packCount := 0
	reconnectAttempts := 0
	needReconnect := true
	var lastMessage []byte

	startTime := time.Now()
	scanner := bufio.NewScanner(file)

	for {
		// Попытка подключения
		if needReconnect {
			conn, err = net.Dial("tcp", host+":"+port)
			if err != nil {
				fmt.Printf("HOST %s PORT %s not connected, try %d\n", host, port, reconnectAttempts)
				reconnectAttempts++
				if reconnectAttempts > RECONNECT_ATTEMPTS {
					fmt.Printf("Connection to HOST %s PORT %s not established\n", host, port)
					return
				}
				time.Sleep(RECONNECT_DELAY)
				continue
			}
			needReconnect = false
			reconnectAttempts = 0
			defer conn.Close()
		}

		// Читаем следующую строку из файла
		if !scanner.Scan() {
			// Файл закончился — завершаем программу
			fmt.Printf("File ended. Total packs sent: %d\n", packCount)
			fmt.Printf("Total duration: %.2f seconds\n", time.Since(startTime).Seconds())

			if err := scanner.Err(); err != nil {
				fmt.Printf("Error reading file: %v\n", err)
			}
			return // завершаем программу
		}

		line := scanner.Text()
		packCount++

		// Сохраняем последнее сообщение
		lastMessage = []byte(line + "\n")
		if len(lastMessage) == 0 {
			lastMessage = []byte("\n")
		}

		// Отправка данных
		_, err := conn.Write(lastMessage)
		if err != nil {
			fmt.Printf("Send error: %v\n", err)
			needReconnect = true
			conn.Close()
			continue
		}

		fmt.Printf("Number: %d\n", packCount)
		fmt.Printf("Sent: %s", string(lastMessage))
		time.Sleep(time.Duration(delay) * time.Millisecond)
	}
}

func printHelp() {
	fmt.Println(`
TCP Client - Send messages from file to TCP server

Usage:
  tcp-client [options]

Options:
  -host, -h     Server host address (default: "127.0.0.1")
  -port, -p     Server port (default: "9000")
  -delay, -d    Delay between messages in milliseconds (default: 100)
  -help, -?     Show this help message

Examples:
  # Run with default settings
  tcp-client
  
  # Send to remote server with custom delay
  tcp-client -host 192.168.1.100 -port 8080 -delay 200
  
  # Short syntax
  tcp-client -h 10.0.0.1 -p 9001 -d 150
`)
}
