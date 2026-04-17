package main

import (
	"bufio"
	"fmt"
	"net"
	"os"
	"time"
)

const (
	HOST               = "192.168.0.199" // The server's hostname or IP address
	PORT               = "65431"         // The port used by the server
	RECONNECT_ATTEMPTS = 15
	RECONNECT_DELAY    = 100 * time.Millisecond
	SEND_INTERVAL      = 500 * time.Millisecond
)

func main() {
	file, err := os.Open("fpnat.rea")
	if err != nil {
		fmt.Printf("Error opening file: %v\n", err)
		return
	}
	defer file.Close()

	var conn net.Conn
	uCnt := 0
	uCntConn := 0
	flgSendErr := true
	var lastMessage []byte
	var countLastMessage int = 0

	startTime := time.Now()
	scanner := bufio.NewScanner(file)
	fileEnded := false

	for {
		// Попытка подключения
		if flgSendErr {
			conn, err = net.Dial("tcp", HOST+":"+PORT)
			if err != nil {
				fmt.Printf("HOST %s PORT %s not connected, try %d\n", HOST, PORT, uCntConn)
				uCntConn++
				if uCntConn > RECONNECT_ATTEMPTS {
					fmt.Printf("Connection to HOST %s PORT %s not established\n", HOST, PORT)
					break
				}
				time.Sleep(RECONNECT_DELAY)
				continue
			}
			flgSendErr = false
			uCntConn = 0
			defer conn.Close()
		}

		if !flgSendErr {
			// Если файл ещё не закончился — читаем следующую строку
			if !fileEnded {
				if !scanner.Scan() {
					fileEnded = true
					fmt.Printf("File ended. Packs send: %d. Starting to repeat last message every %v\n",
						uCnt, SEND_INTERVAL)
					fmt.Printf("Продолжительность передачи, с: %.2f\n", time.Since(startTime).Seconds())

					// Проверяем, было ли хоть одно сообщение
					if lastMessage == nil {
						lastMessage = []byte("\n")
					}
					continue // переходим к отправке последнего сообщения
				}

				line := scanner.Text()
				uCnt++

				// Сохраняем последнее сообщение для последующей отправки
				lastMessage = []byte(line + "\n")
				if len(lastMessage) == 0 {
					lastMessage = []byte("\n")
				}

				// Отправка данных
				_, err := conn.Write(lastMessage)
				if err != nil {
					fmt.Printf("Send error: %v\n", err)
					flgSendErr = true
					conn.Close()
					continue
				}

				fmt.Printf("number: %d\n", uCnt)
				fmt.Printf("Отправлено: %s", string(lastMessage))
				time.Sleep(1100 * time.Millisecond)
			} else {
				// Файл закончился — отправляем последнее сообщение каждые полсекунды
				countLastMessage++
				fmt.Println(countLastMessage)
				_, err := conn.Write(lastMessage)
				if err != nil {
					fmt.Printf("Send error (repeating): %v\n", err)
					flgSendErr = true
					conn.Close()
					continue
				}

				fmt.Printf("Repeating last message: %s", string(lastMessage))
				time.Sleep(SEND_INTERVAL) // пауза 500 мс между повторами
			}
		}
	}

	if err := scanner.Err(); err != nil {
		fmt.Printf("Error reading file: %v\n", err)
	}
}
