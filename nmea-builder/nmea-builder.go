package main

import (
	"encoding/binary"
	"fmt"
	"io"
	"net"
	"os"
	"os/signal"
	"syscall"
)

const (
	PacketTypeRaw      = 0x01
	PacketTypeFiltered = 0x02
	PacketSize         = 31 // 1 + 8 + 8 + 4 + 8 + 2
)

type Coordinates struct {
	Latitude   float64
	Longitude  float64
	Speed      float32
	TimeL      int64 // milliseconds
	Satellites int16
}

func parsePacket(data []byte) (packetType byte, coord Coordinates, err error) {
	if len(data) != PacketSize {
		err = fmt.Errorf("invalid packet size: expected %d, got %d", PacketSize, len(data))
		return
	}
	packetType = data[0]

	// Helper to read little-endian numbers
	readDouble := func(offset int) float64 {
		return float64(binary.LittleEndian.Uint64(data[offset : offset+8]))
	}
	readFloat := func(offset int) float32 {
		return float32(binary.LittleEndian.Uint32(data[offset : offset+4]))
	}
	readInt64 := func(offset int) int64 {
		return int64(binary.LittleEndian.Uint64(data[offset : offset+8]))
	}
	readInt16 := func(offset int) int16 {
		return int16(binary.LittleEndian.Uint16(data[offset : offset+2]))
	}

	coord.Latitude = readDouble(1)
	coord.Longitude = readDouble(9)
	coord.Speed = readFloat(17)
	coord.TimeL = readInt64(21)
	coord.Satellites = readInt16(29)

	return
}

func handleConnection(conn net.Conn) {
	defer conn.Close()
	fmt.Printf("[Server] New connection from %s\n", conn.RemoteAddr())

	for {
		buf := make([]byte, PacketSize)
		_, err := io.ReadFull(conn, buf)
		if err != nil {
			if err != io.EOF {
				fmt.Printf("[Server] Read error from %s: %v\n", conn.RemoteAddr(), err)
			}
			break
		}

		packetType, coord, err := parsePacket(buf)
		if err != nil {
			fmt.Printf("[Server] Parse error: %v\n", err)
			continue
		}

		typeStr := "RAW"
		if packetType == PacketTypeFiltered {
			typeStr = "FILTERED"
		}

		fmt.Printf("[%s] Lat: %.6f, Lon: %.6f, Speed: %.2f m/s, Satellites: %d, Time: %d\n",
			typeStr, coord.Latitude, coord.Longitude, coord.Speed, coord.Satellites, coord.TimeL)
	}
}

func main() {
	// Порт можно передать аргументом командной строки или использовать по умолчанию
	port := "45555"
	if len(os.Args) > 1 {
		port = os.Args[1]
	}

	listener, err := net.Listen("tcp", ":"+port)
	if err != nil {
		fmt.Printf("Failed to start server on port %s: %v\n", port, err)
		os.Exit(1)
	}
	defer listener.Close()

	fmt.Printf("Go coordinates receiver listening on port %s\n", port)

	// Graceful shutdown on Ctrl+C
	sigChan := make(chan os.Signal, 1)
	signal.Notify(sigChan, syscall.SIGINT, syscall.SIGTERM)

	go func() {
		<-sigChan
		fmt.Println("\nShutting down server...")
		listener.Close()
	}()

	for {
		conn, err := listener.Accept()
		if err != nil {
			// Если listener закрыт из-за завершения, просто выходим
			break
		}
		go handleConnection(conn)
	}

	fmt.Println("Server stopped")
}
