# BİL 304 - İşletim Sistemleri Dönem Ödevi: ELF Analiz Raporu

**Hazırlayan:** Umut Zehir (20060330)  
**Üniversite:** Ondokuz Mayıs Üniversitesi  
**Ders:** BİL 304 - İşletim Sistemleri  
**Konu:** MSP430 (udp-client.z1) ve ARM Cortex-M4F (base-demo.simplelink) Bellenim Analizleri

---

## Giriş ve Metot

Bu raporda, ödev kapsamında verilen `udp-client.z1` (MSP430) ve `base-demo.simplelink` (ARM CC1352R) firmware dosyalarının ELF yapıları incelenmiştir. Analizler için Contiki-NG araç zincirinde bulunan `msp430-readelf`, `msp430-objdump`, `msp430-size` ve standard `readelf` komutları kullanılmıştır. Dosyaların header bilgileri, section listeleri ve sembol tabloları okunarak aşağıdaki sonuçlar çıkarılmıştır.

---

## 1. Binary Kimlik Analizi (ELF Header)

Komut satırından aldığımız ELF header bilgilerine göre dosyaların genel özellikleri aşağıdaki gibidir:

| Parametre | `udp-client.z1` (MSP430) | `base-demo.simplelink` (ARM CC1352R) |
| :--- | :--- | :--- |
| **Dosya Tipi** | ELF Executable | ELF Executable |
| **Sınıf (Class)** | 32-bit (ELF32) | 32-bit (ELF32) |
| **Data (Endianness)** | Little Endian | Little Endian |
| **Mimari (Machine)** | TI MSP430 (Machine Code: 0x69) | ARM (Machine Code: 0x28) |
| **Giriş Adresi (Entry Point)** | `0x3100` | `0x6751` (Thumb modu nedeniyle gerçek adres: `0x6750`) |
| **Bölüm Sayısı (Sections)** | 20 | 31 |

### Yorumlar:
*   **32-bit Mimari:** İki dosya da 32-bit formatında paketlenmiştir. MSP430 aslında 16-bit bir işlemci çekirdeğine sahip olsa da derleyici dosyayı 32-bit ELF olarak çıkarmıştır. ARM Cortex-M4F ise zaten 32-bit mimariye sahiptir.
*   **Endianness:** İkisi de Little Endian kullanıyor. Veriler belleğe en önemsiz bayttan başlanarak tersten yerleştiriliyor. UDP haberleşmesinde paket hazırlarken buna dikkat etmek gerekir.
*   **Giriş Adresi (Entry Point):**
    *   `udp-client.z1` dosyasının başlangıç adresi olan `0x3100`, MSP430 işlemcisinin Flash bellek başlangıç bölgesidir. Cihaz boot ettiğinde program bu adrese dallanarak Contiki-NG başlangıç kodlarını çalıştırır.
    *   `base-demo.simplelink` başlangıç adresi `0x6751`'dir. ARM mimarisinde tek sayılar Thumb komut setini gösterir. İşlemci dallanırken adresi `0x6750` reset vektörü olarak kullanır.

---

## 2. Temel Bölümler (Sections) ve Anlamları

`msp430-readelf -S` ve `readelf -S` komutları ile elde edilen bölüm listesi ve boyutları aşağıda özetlenmiştir:

### A. `udp-client.z1` (MSP430) Bölüm Yapısı
*   **.text** (`0x3100` - `41,140 byte`): Çalıştırılabilir kodların olduğu Flash bellek bölgesidir.
*   **.rodata** (`0xd1b4` - `1,338 byte`): Değiştirilemeyen sabit veriler (sabit string ifadeler vb.) Flash bellekte tutulur.
*   **.data** (`0x1100` - `336 byte`): Başlangıç değeri olan global değişkenler. Flash'ta durur ama boot sırasında RAM'deki `0x1100` adresine kopyalanır.
*   **.bss** (`0x1250` - `5,886 byte`): Başlangıç değeri olmayan global değişkenlerin tutulduğu RAM alanıdır. Başlangıçta 0 yapılır.
*   **.vectors** (`0xffc0` - `64 byte`): Kesme (interrupt) adreslerini tutan vektör tablosudur. MSP430'da yeri sabittir.

### B. `base-demo.simplelink` (ARM CC1352R) Bölüm Yapısı
*   **.resetVecs** (`0x0` - `64 byte`): Kesme vektör tablosudur. Başlangıçta stack pointer ve reset handler adreslerini tutar. ARM donanımı gereği `0x0` adresindedir.
*   **.text** (`0x40` - `68,820 byte`): Çalıştırılabilir kodların olduğu Flash alanıdır.
*   **.rodata** (`0x10d14` - `2,413 byte`): Salt okunur sabitlerin saklandığı Flash bölgesidir.
*   **.data** (`0x20001b20` - `1,192 byte`): RAM'de yer alan ve başlangıç değeri olan global değişkenlerdir.
*   **.bss** (`0x200020d8` - `12,584 byte`): RAM'de yer alan ve sıfırlanacak olan değişkenler için ayrılan bölgedir.
*   **.ccfg** (`0x57fa8` - `88 byte`): Müşteri Yapılandırma ayarlarıdır. CC1352R flash belleğinin en üst adresinde (352KB limitinde) yer alır. Boot seçenekleri ve donanım kilidi ayarları buradadır.

---

## 3. Kod ve Veri Boyutlarının Analizi (Bellek Tüketimi)

Flash ve RAM kullanımları kabaca şu şekilde hesaplanır:
*   **Flash (ROM) Tüketimi:** `.text` + `.rodata` + `.data` + vectors
*   **RAM Tüketimi:** `.data` + `.bss`

### `udp-client.z1` (Zolertia Z1)
*   **Flash:** 41140 + 1338 + 336 + 64 = **42,878 byte (~41.8 KB)**
*   **RAM:** 336 + 5886 = **6,222 byte (~6 KB)**
*   **Bellek Yorumu:** Zolertia Z1 üzerinde 92KB Flash ve 8KB RAM vardır. Bizim bellenim RAM'in yaklaşık %75'ini kaplıyor. RAM sınırı zorlandığı için büyük tampon bellekler (buffer) tanımlarken dikkatli olunmalıdır (ödevde buffer'ları 64 bayt tutmamızın nedeni budur).

### `base-demo.simplelink` (ARM CC1352R)
*   **Flash:** 64 + 68820 + 2413 + 1192 + 88 = **72,577 byte (~70.8 KB)**
*   **RAM:** 1192 + 12584 = **13,776 byte (~13.4 KB)**
*   **Bellek Yorumu:** CC1352R üzerinde 352KB Flash ve 80KB RAM sunar. Bu bellenim Flash'ın %20'sini, RAM'in %17'sini kullanıyor. Bellek fazlasıyla yeterli olduğu için çift imajlı OTA (Slot A ve Slot B) sistemleri rahatlıkla kurulabilir.

---

## 4. Sembol Tablosu ve Kritik Sembollerin Analizi

Sembol tablosu, koddaki fonksiyon ve global değişkenlerin adreslerini tutar. `msp430-nm` veya `readelf -s` ile bakıldığında tespit edilen önemli bazı semboller:

### `udp-client.z1` Sembolleri:
*   `process_thread_accmeter_process` (`0x389c`): Zolertia Z1 üzerindeki ivmeölçer (accelerometer) sensörünü yöneten Contiki-NG sürecidir.
*   `accm_read_reg` (`0x3848`): İvmeölçer yazmaçlarını SPI/I2C üzerinden okumak için donanım sürücüsü fonksiyonudur.
*   `uart0_input_handler` (`0x225c`): UART üzerinden seri veri geldiğinde çalışan callback fonksiyon işaretçisidir.

### `base-demo.simplelink` Sembolleri:
*   `resetVectors` (`0x0`): ARM başlangıç vektör dizisidir.
*   `process_thread_base_demo_process` (`0x5b9`): Ana Contiki-NG uygulamasını koşturan protothread fonksiyonudur.
*   `debugHardfault` (`0x1087f`): Sistemde donanımsal hata (hardfault) oluştuğunda debug etmek için çağrılan fonksiyondur.

---

## 5. Kesme Vektörleri ve Başlangıç Adresi İlişkisi

Mikrodenetleyici donanımı açıldığında reset vektörüne bakarak çalışmaya başlar:
*   **MSP430 (`udp-client.z1`):** Kesme tablosu Flash'ın en sonundaki `.vectors` (`0xffc0` - `0xffff`) alanında yer alır. Reset anında işlemci doğrudan `0xfffe` adresinde yazan 16-bitlik adresi okur. Bizim dosyada bu vektör işlemciyi `0x3100` giriş adresine yönlendirmektedir.
*   **ARM Cortex-M4F (`base-demo.simplelink`):** Reset vektörü `.resetVecs` adıyla `0x0` adresinde başlar. İşlemci reset anında:
    1.  `0x0` adresinden başlangıç Stack Pointer adresini okur.
    2.  `0x04` adresinden Reset Handler adresini okur (`0x6751`) ve programı buradan çalıştırır.

---

## 6. ELF Executable ile Ham Binary Karşılaştırması

*   **ELF Dosyası:** İçinde debug (hata ayıklama) bilgileri, sembol isimleri, adresler ve bölüm tabloları gibi ekstra metadata barındırır. Geliştirme yaparken veya GDB kullanırken gereklidir ama boyutu büyüktür (100KB-600KB arası).
*   **Ham Binary (.bin):** Sadece doğrudan işlemcinin çalıştıracağı makine kodlarını (.text ve .data) barındırır. Ekstra hiçbir bilgi barındırmaz. Ağ üzerinden (OTA) dosya gönderirken gereksiz boyut oluşturup haberleşmeyi yavaşlatmamak için ELF dosyası `objcopy` ile ham binary'e dönüştürülüp gönderilir.

---

## 7. Bellek Yerleşim Haritası (CC1352R SoC)

Analiz ettiğimiz `base-demo.simplelink` belleniminin CC1352R (352KB Flash, 80KB RAM) donanımı üzerindeki fiziksel yerleşimi şu şekildedir:

### Flash Bellek Yerleşimi (0x00000000 - 0x00058000)
*   `0x00000000` - `0x0000003F` (64 byte): Kesme vektörleri (`.resetVecs`)
*   `0x00000040` - `0x00010D13` (68.8 KB): Program Kodu (`.text`)
*   `0x00010D14` - `0x00011681` (2.4 KB): Salt Okunur Veriler (`.rodata`)
*   `0x00011682` - `0x00057FA7` (~280 KB): **Boş Flash Alanı (OTA yedek slotu veya dosya sistemi için boş alan)**
*   `0x00057FA8` - `0x00057FFF` (88 byte): Donanım Ayarları (`.ccfg`)

### SRAM Bellek Yerleşimi (0x20000000 - 0x20014000)
*   `0x20001B20` - `0x20001FC7` (1.2 KB): RAM'deki global değişkenler (`.data`)
*   `0x200020D8` - `0x200051EF` (12.3 KB): RAM'deki sıfırlanan değişkenler (`.bss`)
*   `0x20005200` - `0x200052FF` (256 byte): Heap alanı (`.heap`)
*   `0x20005300` - `0x20014000` (~60 KB): **Boş RAM Alanı (Stack ve dinamik kullanımlar için)**
