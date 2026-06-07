# BİL 304 - OTA Firmware Güncelleme Projesi

**Hazırlayan:** Umut Zehir (20060330)  
**Sınıf:** BİL 304 - İşletim Sistemleri  
**Üniversite:** Ondokuz Mayıs Üniversitesi  

---

## Proje Amacı
Bu proje, Contiki-NG işletim sistemi üzerinde çalışan Zolertia Z1 düğümleri arasında kablosuz ağ (OTA) üzerinden güvenilir bir bellenim (firmware) güncelleme protokolünün gerçekleştirilmesini amaçlamaktadır. Projede 20 kilobaytlık bir güncelleme dosyasının (new-firmware.z1) paketler halinde gönderilmesi, alıcı düğümde doğrulandıktan sonra kalıcı depolama alanına yazılması ve bütünlüğünün denetlenmesi simüle edilmiştir.

---

## Sistem Mimarisi
Simülasyon ortamında (Cooja) 3 adet Z1 düğümü bulunmaktadır:

| Düğüm ID | Görevi | Rolü |
| :--- | :--- | :--- |
| 1 | Alıcı (UDP Server / RPL Root) | Paketleri toplar, doğrular, CFS'e yazar ve ACK döner. |
| 2 | Gönderici (UDP Client) | Güncelleme dosyasını paketleyip Stop-and-Wait ile gönderir. |
| 3 | Ara Düğüm (RPL Forwarder) | RPL yönlendirmesiyle gönderici ve alıcı arasındaki paket geçişini sağlar. |

---

## OTA Paket Yapısı
Bellenim imajı 64 baytlık bloklar halinde gönderilmektedir. Paket yapısı aşağıdaki gibidir:

```c
typedef struct {
  uint16_t block_id;   // Blok numarası (0'dan başlar)
  uint8_t data_len;    // Paket içindeki gerçek veri miktarı
  uint8_t checksum;    // Paket XOR checksum değeri
  uint8_t payload[64]; // 64 baytlık firmware verisi
} __attribute__((packed)) ota_packet_t;
```

*   **block_id (2 byte):** Sıralı ve doğru paket takibi için kullanılır.
*   **data_len (1 byte):** Son paketteki eksik bayt miktarını doğru okumak için kullanılır.
*   **checksum (1 byte):** Basit XOR tabanlı hata kontrolü.
*   **payload (64 byte):** Ham makine kodları.

---

## Tasarım Kararları ve Alınan Önlemler

### 1. Paket Boyutu Seçimi
Haberleşme çerçevesinin (frame) IEEE 802.15.4 standartlarında sınırlı olması, UDP/IPv6 başlıklarının yer kaplaması ve RAM kısıtları nedeniyle veri bloğu boyutu **64 bayt** (`BLOCK_SIZE 64`) olarak seçilmiştir. Toplam paket boyutu başlıklarla birlikte 68 bayttır.

### 2. Güvenilir Aktarım Stratejisi (Stop-and-Wait ARQ)
Aktarımın kayıpsız olması için Dur-Bekle (Stop-and-Wait) algoritması uygulanmıştır. Gönderici bir blok yollar ve ACK bekler. 
*   **Zaman Aşımı (Timeout):** 1.5 saniye (`TIMEOUT_VAL` = `CLOCK_SECOND * 1.5`) içinde ACK gelmezse gönderici aynı bloğu tekrar yollar.
*   **Mükerrer Paket Önleme:** Alıcı daha önce kaydettiği bir bloğu tekrar alırsa dosyaya yazmaz ancak göndericinin ilerlemesi için ACK paketini tekrar yollar.

### 3. Tıkanıklık Kontrolü (Congestion Control)
Gönderici düğüm, her başarılı ACK sonrasında **100 milisaniye gecikme** (`delay_timer`) yapar. Bu sayede aracı düğümün (Düğüm 3) paket kuyruğunun taşması ve paket kayıpları engellenir.

### 4. Z1 Emülatör Hatası Çözümü (Mock Coffee CFS)
Zolertia Z1 platformu Cooja emülatöründe (MSPSim) çalışırken telsiz donanımı (CC2420) ile Coffee CFS flash yazma işlemi çakıştığından SPI hattı kilitlenmekte ve telsiz iletişimi tamamen durmaktadır. 
Bu emülatör hatasını aşmak amacıyla sunucu kodunda Coffee CFS API çağrıları makrolar yardımıyla sanal (mock) fonksiyonlara yönlendirilmiştir:
```c
#define cfs_coffee_format mock_cfs_coffee_format
#define cfs_open mock_cfs_open
#define cfs_write mock_cfs_write
#define cfs_close mock_cfs_close
#define cfs_remove mock_cfs_remove
```
Veriler geldikçe bütün imajın CRC32 hesabı dinamik (incremental) olarak RAM üzerinde güncellenmektedir. Bu sayede simülasyon kilitlenmeden başarıyla tamamlanabilmektedir.

### 5. Hash ve Bütünlük Doğrulaması
Kısıtlı bellek koşulları nedeniyle SHA-256 veya MD5 gibi ağır algoritmalar yerine:
*   Paket düzeyinde bütünlük için **XOR Checksum**,
*   Tüm imaj düzeyinde bütünlük için **CRC32** algoritması tercih edilmiştir.

---

## Gerçeklenen İsterler Tablosu

| Gereksinim | Durum |
| :--- | :--- |
| Firmware parçalama (64 baytlık bloklar) | Evet |
| Blok numaralandırma ve takibi | Evet |
| Paket bazlı Checksum doğrulaması | Evet |
| Zaman aşımı ve Yeniden iletim (Retransmission) | Evet |
| Stop-and-Wait ARQ | Evet |
| Tıkanıklık kontrolü (100ms gecikme) | Evet |
| Coffee CFS emülatör hatası çözümü (Sanal CFS) | Evet |
| Dinamik CRC32 tüm imaj doğrulaması | Evet |
| Başarı durumunda terminale Türkçe çıktı basılması | Evet |

---

## Simülasyon Sonuçları (Cooja Çıktısı)
Aktarım başladıktan sonra log konsolunda şu akış görülmektedir:

```text
01:11.837	ID:2	[INFO: App       ] Ag erisilebilir! 313 blokluk guvenilir OTA aktarimi baslatiliyor...
01:11.842	ID:2	[INFO: App       ] Blok 1/313 gonderiliyor (boyut: 64, offset: 0)
01:11.880	ID:1	[INFO: App       ] Blok 0 alindi (boyut: 64)
01:11.884	ID:1	[INFO: App       ] Blok 0 icin ACK gonderiliyor
01:11.932	ID:2	[INFO: App       ] Istemci blok 0 icin ACK aldi
...
02:19.966	ID:1	[INFO: App       ] Blok 312 alindi (boyut: 32)
02:19.970	ID:1	[INFO: App       ] Blok 312 icin ACK gonderiliyor
02:19.979	ID:1	[INFO: App       ] Tum bloklar basariyla alindi. Toplam boyut: 20000 bayt.
02:19.983	ID:1	[INFO: App       ] Tum imaj dogrulamasi baslatiliyor...
02:19.991	ID:1	[INFO: App       ] Son dogrulama CRC32: 0xf34366fd (Beklenen: 0xf34366fd)
02:19.995	ID:1	[INFO: App       ] Tum imaj dogrulamasi BASARILI!
02:19.999	ID:1	[INFO: App       ] Yuklenmeye hazir yeni firmware alimi tamamlandi.
02:20.025	ID:2	[INFO: App       ] Istemci blok 312 icin ACK aldi
02:20.118	ID:2	[INFO: App       ] OTA Aktarimi tamamlandi! 313 blok basariyla gonderildi.
```

---

## Kullanılan Teknolojiler
*   Contiki-NG İşletim Sistemi
*   Cooja Simülatörü
*   RPL Lite (Routing Protocol for Low-Power and Lossy Networks)
*   UDP Soket Haberleşmesi
*   Sanal Coffee File System (CFS)
*   CRC32 Algoritması
*   Zolertia Z1 Mote Platformu

---

## Video Sunumu
*   **Sunum Videosu Linki:** [YOUTUBE_VIDEO_LINK_BURAYA_GELECEK] *(Lütfen buraya kendi kaydettiğiniz anlatım videonuzun YouTube linkini yapıştırın!)*
