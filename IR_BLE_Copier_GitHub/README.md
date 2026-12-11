# IR_BLE_Copier - ESP32-S3 Super Mini

## Thay doi trong ban nay
Trong `Save list IR`, nhan va giu nut OK de phat lap lai mau hong ngoai.
Tha nut OK de dung. Khoang nghi giua cac lan phat da duoc giam tu 40 ms xuong 10 ms.

## Phan cung can co
- ESP32-S3 Super Mini
- OLED SSD1306 I2C 128x64, dia chi 0x3C
- Module thu hong ngoai 38 kHz, vi du VS1838B
- Mach phat hong ngoai: LED IR 940 nm; nen dung transistor NPN va dien tro phu hop de dieu khien LED thay vi cap truc tiep dong lon tu GPIO
- Module microSD (FAT32)
- 3 nut nhan: UP, DOWN, OK

## So do chan theo ma nguon
| Chuc nang | ESP32-S3 |
|---|---:|
| OLED SDA | GPIO12 |
| OLED SCL | GPIO13 |
| microSD CS | GPIO11 |
| microSD MOSI | GPIO10 |
| microSD SCK | GPIO9 |
| microSD MISO | GPIO8 |
| Nut UP | GPIO1 |
| Nut DOWN | GPIO2 |
| Nut OK | GPIO6 |
| IR TX | GPIO5 |
| IR RX | GPIO4 |

Nut nhan noi giua GPIO va GND (dung INPUT_PULLUP).

## Thu vien Arduino can cai
- Adafruit SSD1306
- Adafruit GFX Library
- IRremoteESP8266
- NimBLE-Arduino 2.x

## Cai dat board
Chon ESP32S3 Dev Module. Trong Arduino IDE, bat USB CDC On Boot neu can.

## Nap va su dung
1. Mo thu muc `IR_BLE_Copier` trong Arduino IDE (file sketch ben trong cung ten voi thu muc).
2. Cai cac thu vien o tren va bien dich/n ap cho ESP32-S3.
3. Thu song bang module thu IR va luu mau vao microSD.
4. Vao `IR transmitter` > `Save list IR`, chon file da luu.
5. Giu OK de phat lap lai; tha OK de dung.

Luu y: module thu va mach phat IR la hai phan rieng. Chi phat thu tren thiet bi ban co quyen dieu khien; khong dung de lam phien hoac can thiep thiet bi cua nguoi khac.
