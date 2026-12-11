#include <SPI.h>
#include <Wire.h>
#include <MFRC522.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ==========================================
// KONFIGURASI AKTUATOR PINTU
// ==========================================
// 0 = Relay + Solenoid Door Lock
// 1 = Motor Servo (misal SG90 / MG996R) (aktif)
#define PAKAI_SERVO 1

#if PAKAI_SERVO
  #include <Servo.h>
  #define SERVO_PIN      6
  #define SUDUT_TERKUNCI 0    // Sesuaikan sudut posisi terkunci
  #define SUDUT_TERBUKA  90   // Sesuaikan sudut posisi terbuka
  Servo servoPintu;
#else
  #define RELAY_PIN        4
  // Kebanyakan modul relay bersifat Active LOW (LOW = ON / buka kunci)
  // Ubah ke false jika modul relay Anda Active HIGH
  #define RELAY_ACTIVE_LOW true
#endif

// ==========================================
// KONFIGURASI LED INDIKATOR
// ==========================================
#define LED_HIJAU_PIN  7   // Menyala saat kartu cocok / berhasil
#define LED_MERAH_PIN  8   // Menyala saat kartu tidak cocok / gagal

// ==========================================
// KONFIGURASI PIN RFID-RC522 (SPI)
// ==========================================
#define SS_PIN   10
#define RST_PIN  9
MFRC522 rfid(SS_PIN, RST_PIN);

// ==========================================
// KONFIGURASI OLED 0.96 INCH (I2C)
// ==========================================
#define SCREEN_WIDTH  128
#define SCREEN_HEIGHT 64
#define OLED_RESET    -1
#define OLED_ADDR     0x3C   // Ganti ke 0x3D jika layar tidak menyala
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

// ==========================================
// KONFIGURASI KARTU RFID YANG DIIZINKAN
// ==========================================
// Mendukung kartu 4 byte (MIFARE standar) maupun 7 byte (e-KTP / e-Money / NTAG).
// Cara cek UID: tempelkan kartu -> lihat di OLED atau Serial Monitor (9600 baud).
struct KartuRFID {
  byte panjang;
  byte uid[7];
};

const KartuRFID DAFTAR_KARTU[] = {
  {4, {0xBB, 0xD4, 0x32, 0x54}},                   // Kartu 1 (4 byte)
  {4, {0x5A, 0x86, 0xA9, 0xD4}},                   // Kartu 2 (4 byte)
  {7, {0x18, 0x82, 0x35, 0xE5, 0x59, 0x98, 0x3A}}  // Kartu 3 (7 byte)
};
const byte JUMLAH_KARTU = sizeof(DAFTAR_KARTU) / sizeof(DAFTAR_KARTU[0]);

// Durasi pintu terbuka sebelum terkunci kembali secara otomatis (ms)
const unsigned long DURASI_BUKA_MS    = 5000;  // 5 detik
const unsigned long DURASI_DITOLAK_MS = 2500;  // 2.5 detik

// ==========================================
// STATUS SISTEM
// ==========================================
enum StatusPintu {
  STATUS_TERKUNCI,
  STATUS_TERBUKA,
  STATUS_DITOLAK
};

StatusPintu statusSaatIni = STATUS_TERKUNCI;
unsigned long waktuMulaiStatus = 0;
int detikTerakhir = -1;

// ==========================================
// FUNGSI KONTROL KUNCI PINTU
// ==========================================
void bukaKunci() {
#if PAKAI_SERVO
  servoPintu.write(SUDUT_TERBUKA);
#else
  digitalWrite(RELAY_PIN, RELAY_ACTIVE_LOW ? LOW : HIGH);
#endif
}

void kunciPintu() {
#if PAKAI_SERVO
  servoPintu.write(SUDUT_TERKUNCI);
#else
  digitalWrite(RELAY_PIN, RELAY_ACTIVE_LOW ? HIGH : LOW);
#endif
}

// ==========================================
// FUNGSI KONTROL LED INDIKATOR
// ==========================================
void ledStandby() {
  digitalWrite(LED_HIJAU_PIN, LOW);
  digitalWrite(LED_MERAH_PIN, LOW);
}

void ledBerhasil() {
  digitalWrite(LED_HIJAU_PIN, HIGH);
  digitalWrite(LED_MERAH_PIN, LOW);
}

void ledGagal() {
  digitalWrite(LED_HIJAU_PIN, LOW);
  digitalWrite(LED_MERAH_PIN, HIGH);
}

// ==========================================
// FUNGSI TAMPILAN OLED
// ==========================================
void gambarHeader(const __FlashStringHelper* teks, int xPos) {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(xPos, 4);
  display.print(teks);
  display.drawFastHLine(0, 15, SCREEN_WIDTH, SSD1306_WHITE);
}

void tampilPintuTerkunci() {
  gambarHeader(F("SISTEM PINTU RFID"), 13);

  display.setTextSize(2);
  display.setCursor(34, 19);
  display.print(F("PINTU"));
  display.setCursor(16, 37);
  display.print(F("TERKUNCI"));

  display.setTextSize(1);
  display.setCursor(10, 56);
  display.print(F("Tempelkan Kartu..."));
  display.display();
}

void tampilPintuTerbuka(int sisaDetik) {
  gambarHeader(F("AKSES DITERIMA"), 22);

  display.setTextSize(2);
  display.setCursor(34, 19);
  display.print(F("PINTU"));
  display.setCursor(22, 37);
  display.print(F("TERBUKA"));

  display.setTextSize(1);
  display.setCursor(13, 56);
  display.print(F("Kunci lagi: "));
  display.print(sisaDetik);
  display.print(F(" dtk"));
  display.display();
}

void tampilAksesDitolak(const byte* uid, byte panjang) {
  gambarHeader(F("AKSES DITOLAK!"), 22);

  display.setTextSize(2);
  display.setCursor(34, 19);
  display.print(F("KARTU"));
  display.setCursor(16, 37);
  display.print(F("DITOLAK!"));

  display.setTextSize(1);
  if (panjang <= 4) {
    display.setCursor(16, 56);
    display.print(F("UID:"));
    for (byte i = 0; i < panjang; i++) {
      display.print(' ');
      if (uid[i] < 0x10) display.print('0');
      display.print(uid[i], HEX);
    }
  } else {
    display.setCursor(10, 56);
    display.print(F("UID:"));
    byte maksTampil = (panjang > 7) ? 7 : panjang;
    for (byte i = 0; i < maksTampil; i++) {
      if (uid[i] < 0x10) display.print('0');
      display.print(uid[i], HEX);
    }
  }
  display.display();
}

// ==========================================
// FUNGSI CEK UID KARTU
// ==========================================
bool cekKartuValid(const byte* uid, byte panjang) {
  for (byte k = 0; k < JUMLAH_KARTU; k++) {
    if (panjang != DAFTAR_KARTU[k].panjang) continue;

    bool cocok = true;
    for (byte i = 0; i < panjang; i++) {
      if (uid[i] != DAFTAR_KARTU[k].uid[i]) {
        cocok = false;
        break;
      }
    }
    if (cocok) return true;
  }
  return false;
}

void cetakUidKeSerial(const byte* uid, byte panjang) {
  Serial.print(F("UID Terdeteksi: {"));
  for (byte i = 0; i < panjang; i++) {
    Serial.print(F("0x"));
    if (uid[i] < 0x10) Serial.print('0');
    Serial.print(uid[i], HEX);
    if (i < panjang - 1) Serial.print(F(", "));
  }
  Serial.println('}');
}

// ==========================================
// SETUP
// ==========================================
void setup() {
  Serial.begin(9600);

  // Inisialisasi LED indikator
  pinMode(LED_HIJAU_PIN, OUTPUT);
  pinMode(LED_MERAH_PIN, OUTPUT);
  ledStandby();

  // Inisialisasi aktuator pintu dalam posisi terkunci
#if PAKAI_SERVO
  servoPintu.attach(SERVO_PIN);
  kunciPintu();
#else
  kunciPintu();  // Set logika terkunci sebelum OUTPUT agar relay tidak klik saat boot
  pinMode(RELAY_PIN, OUTPUT);
#endif

  // Inisialisasi OLED 0.96 inch
  Wire.begin();
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    ledGagal();
    Serial.println(F("Gagal inisialisasi OLED SSD1306! Cek kabel & alamat I2C."));
    while (true) {
      delay(100);
    }
  }

  // Inisialisasi RFID-RC522
  SPI.begin();
  rfid.PCD_Init();

  tampilPintuTerkunci();
  Serial.println(F("Sistem Pintu RFID Siap. Tempelkan kartu..."));
}

// ==========================================
// LOOP UTAMA
// ==========================================
void loop() {
  unsigned long sekarang = millis();

  // 1. Jika pintu sedang terbuka, hitung mundur lalu kunci kembali saat durasi habis.
  //    Tetap lanjut membaca RFID agar kartu salah bisa langsung mengunci pintu.
  if (statusSaatIni == STATUS_TERBUKA) {
    unsigned long berlalu = sekarang - waktuMulaiStatus;
    if (berlalu >= DURASI_BUKA_MS) {
      kunciPintu();
      ledStandby();
      statusSaatIni = STATUS_TERKUNCI;
      detikTerakhir = -1;
      tampilPintuTerkunci();
      Serial.println(F("Pintu terkunci kembali."));
    } else {
      int sisaDetik = (int)((DURASI_BUKA_MS - berlalu + 999) / 1000);
      if (sisaDetik != detikTerakhir) {
        detikTerakhir = sisaDetik;
        tampilPintuTerbuka(sisaDetik);
      }
    }
  } else if (statusSaatIni == STATUS_DITOLAK) {
    // 2. Jika sedang menampilkan pesan ditolak, kembalikan ke standby saat durasi habis.
    //    Tetap lanjut membaca RFID agar kartu yang benar bisa langsung membuka pintu.
    if (sekarang - waktuMulaiStatus >= DURASI_DITOLAK_MS) {
      ledStandby();
      statusSaatIni = STATUS_TERKUNCI;
      tampilPintuTerkunci();
    }
  }

  // 3. Selalu pantau kartu RFID di semua status (standby, terbuka, maupun ditolak)
  if (!rfid.PICC_IsNewCardPresent()) return;
  if (!rfid.PICC_ReadCardSerial()) return;

  if (cekKartuValid(rfid.uid.uidByte, rfid.uid.size)) {
    if (statusSaatIni != STATUS_TERBUKA || (sekarang - waktuMulaiStatus >= 500)) {
      cetakUidKeSerial(rfid.uid.uidByte, rfid.uid.size);
      Serial.println(F("Akses DITERIMA -> Pintu TERBUKA"));
      bukaKunci();
      ledBerhasil();
      statusSaatIni = STATUS_TERBUKA;
      waktuMulaiStatus = millis();
      detikTerakhir = (int)(DURASI_BUKA_MS / 1000);
      tampilPintuTerbuka(detikTerakhir);
    }
  } else {
    if (statusSaatIni != STATUS_DITOLAK || (sekarang - waktuMulaiStatus >= 500)) {
      cetakUidKeSerial(rfid.uid.uidByte, rfid.uid.size);
      Serial.println(F("Akses DITOLAK -> Pintu TERKUNCI"));
      kunciPintu();
      ledGagal();
      statusSaatIni = STATUS_DITOLAK;
      waktuMulaiStatus = millis();
      detikTerakhir = -1;
      tampilAksesDitolak(rfid.uid.uidByte, rfid.uid.size);
    }
  }

  // Hentikan komunikasi dengan kartu agar tidak terbaca berulang-ulang
  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();
}
