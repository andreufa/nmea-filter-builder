def sort_nmea_simple(input_file, output_file):
    """
    Простая версия сортировки NMEA строк по времени
    """
    with open(input_file, 'r') as infile:
        lines = infile.readlines()
    
    def get_time_seconds(line):
        parts = line.strip().split(',')
        if len(parts) >= 2:
            time_str = parts[1]
            try:
                # Преобразуем HHMMSS.SSS в секунды
                h = int(time_str[0:2])
                m = int(time_str[2:4])
                s = float(time_str[4:])
                return h * 3600 + m * 60 + s
            except:
                return 0
        return 0
    
    # Сортируем строки по времени
    sorted_lines = sorted(lines, key=get_time_seconds)
    
    with open(output_file, 'w') as outfile:
        for line in sorted_lines:
            outfile.write(line)
    
    print(f"Сортировка завершена. Результат в {output_file}")

# Пример использования
if __name__ == "__main__":
    input_filename = "cmplx.nmea"  # Замените на путь к вашему файлу
    output_filename = "cmplx_time.nmea"  # Замените на желаемое имя выходного файла
    
    sort_nmea_simple(input_filename, output_filename)