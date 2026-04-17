def process_nmea_file(input_file, output_file):
    """
    Обрабатывает NMEA строки:
    - В $GPRMC заменяет 'V' на 'A' в позиции 2
    - В $GPGGA заменяет '0' на '9' в позиции 6
    """
    try:
        with open(input_file, 'r', encoding='utf-8') as infile, \
             open(output_file, 'w', encoding='utf-8') as outfile:
            
            for line in infile:
                line = line.strip()
                
                if line.startswith('$GPRMC'):
                    # Обработка GPRMC строк
                    parts = line.split(',')
                    if len(parts) > 2 and parts[2] == 'V':
                        parts[2] = 'A'
                        modified_line = ','.join(parts)
                        outfile.write(modified_line + '\n')
                    else:
                        outfile.write(line + '\n')
                        
                elif line.startswith('$GPGGA'):
                    # Обработка GPGGA строк
                    parts = line.split(',')
                    if len(parts) > 6 and parts[6] == '0':
                        parts[6] = '9'
                        modified_line = ','.join(parts)
                        outfile.write(modified_line + '\n')
                    else:
                        outfile.write(line + '\n')
                        
                else:
                    # Все остальные строки без изменений
                    outfile.write(line + '\n')
        
        print(f"Файл успешно обработан. Результат сохранен в {output_file}")
        
    except FileNotFoundError:
        print(f"Ошибка: Файл {input_file} не найден")
    except Exception as e:
        print(f"Произошла ошибка: {e}")

# Пример использования
if __name__ == "__main__":
    input_filename = "cplx_lsn_gnss.nmea"
    output_filename = "cmplx.nmea"
    
    process_nmea_file(input_filename, output_filename)