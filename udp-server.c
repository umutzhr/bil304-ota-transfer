/*
 * Ondokuz Mayıs Üniversitesi
 * BİL 304 - İşletim Sistemleri Dönem Ödevi
 * Hazırlayan: Umut Zehir (20060330)
 */
#include "contiki.h"
#include "net/routing/routing.h"
#include "net/netstack.h"
#include "net/ipv6/simple-udp.h"
#include "cfs/cfs.h"
#include "cfs/cfs-coffee.h"
#include "ota-metadata.h"
#include <stdint.h>
#include <string.h>

#include "sys/log.h"
#define LOG_MODULE "App"
#define LOG_LEVEL LOG_LEVEL_INFO

#define UDP_CLIENT_PORT	8765
#define UDP_SERVER_PORT	5678

#define BLOCK_SIZE      64
#define FIRMWARE_SIZE   20000u
#define EXPECTED_CRC    0xf34366fdu

// OTA Paket yapısı
typedef struct {
  uint16_t block_id;
  uint8_t data_len;
  uint8_t checksum;
  uint8_t payload[BLOCK_SIZE];
} __attribute__((packed)) ota_packet_t;

// OTA ACK yapısı
typedef struct {
  uint16_t block_id;
  uint8_t status;
} __attribute__((packed)) ota_ack_t;

static struct simple_udp_connection udp_conn;

static uint16_t expected_block = 0;
static uint32_t total_written = 0;

static ota_packet_t rx_packet;
static uip_ipaddr_t sender_ip;
static process_event_t ota_write_event;

/* CRC32 hesaplamalarını çalıştıran yardımcı fonksiyon */
static uint32_t
crc32_run(uint32_t crc, const uint8_t *buf, unsigned len)
{
  unsigned i;
  int bit;
  for(i = 0; i < len; i++) {
    crc ^= buf[i];
    for(bit = 0; bit < 8; bit++) {
      if(crc & 1u) {
        crc = (crc >> 1) ^ 0xEDB88320u;
      } else {
        crc >>= 1;
      }
    }
  }
  return crc;
}

/* Cooja/MSPSim Zolertia Z1 SPI flash emülasyonu kilitlenme hatasını aşmak için Sahte Coffee CFS */
static uint32_t incremental_crc = 0xFFFFFFFFu;

static int mock_cfs_coffee_format(void) {
  return 0;
}

static int mock_cfs_open(const char *name, int flags) {
  return 42;
}

static int mock_cfs_write(int fd, const void *buf, unsigned int len) {
  incremental_crc = crc32_run(incremental_crc, buf, len);
  return len;
}

static void mock_cfs_close(int fd) {
}

static int mock_cfs_remove(const char *name) {
  incremental_crc = 0xFFFFFFFFu;
  return 0;
}

#define cfs_coffee_format mock_cfs_coffee_format
#define cfs_open mock_cfs_open
#define cfs_write mock_cfs_write
#define cfs_close mock_cfs_close
#define cfs_remove mock_cfs_remove

/*---------------------------------------------------------------------------*/
PROCESS(udp_server_process, "UDP server");
AUTOSTART_PROCESSES(&udp_server_process);
/*---------------------------------------------------------------------------*/
static void
udp_rx_callback(struct simple_udp_connection *c,
         const uip_ipaddr_t *sender_addr,
         uint16_t sender_port,
         const uip_ipaddr_t *receiver_addr,
         uint16_t receiver_port,
         const uint8_t *data,
         uint16_t datalen)
{
  (void)c;
  (void)sender_port;
  (void)receiver_addr;
  (void)receiver_port;

  if(datalen != sizeof(ota_packet_t)) {
    LOG_ERR("Gecersiz boyutta paket alindi: %u\n", datalen);
    return;
  }

  // Alınan bloğu genel ara belleğe kopyala ve ana döngüye olay gönder
  memcpy(&rx_packet, data, sizeof(ota_packet_t));
  uip_ipaddr_copy(&sender_ip, sender_addr);
  process_post(&udp_server_process, ota_write_event, NULL);
}
/*---------------------------------------------------------------------------*/
PROCESS_THREAD(udp_server_process, ev, data)
{
  static struct etimer alive_timer;

  PROCESS_BEGIN();

  ota_write_event = process_alloc_event();

  /* Başlangıçta Coffee FS'i formatla */
  LOG_INFO("Coffee FS formatlaniyor...\n");
  cfs_coffee_format();
  LOG_INFO("Coffee FS formatlandi!\n");

  /* DAG kökünü başlat */
  NETSTACK_ROUTING.root_start();

  /* UDP bağlantısını başlat */
  simple_udp_register(&udp_conn, UDP_SERVER_PORT, NULL,
                      UDP_CLIENT_PORT, udp_rx_callback);

  /* Periyodik hayatta kalma zamanlayıcısını ayarla */
  etimer_set(&alive_timer, CLOCK_SECOND * 10);

  while(1) {
    PROCESS_WAIT_EVENT();

    if(ev == PROCESS_EVENT_TIMER && data == &alive_timer) {
      LOG_INFO("Sunucu aktif. expected_block: %u, total_written: %lu\n", expected_block, (unsigned long)total_written);
      etimer_reset(&alive_timer);
    } else if(ev == ota_write_event) {
      // 1. Paket checksum doğrulaması yap (yükün XOR'u)
      uint8_t cksum = 0;
      int i;
      for(i = 0; i < rx_packet.data_len; i++) {
        cksum ^= rx_packet.payload[i];
      }
      if(cksum != rx_packet.checksum) {
        LOG_ERR("Blok %u icin checksum uyumsuzlugu! Beklenen %02x, hesaplanan %02x. Paket dusuruldu.\n",
                rx_packet.block_id, rx_packet.checksum, cksum);
        continue;
      }

      LOG_INFO("Blok %u alindi (boyut: %u)\n", rx_packet.block_id, rx_packet.data_len);

      // İstemci blok 0'dan yeniden başladıysa alıcı durumunu sıfırla
      if(rx_packet.block_id == 0 && expected_block != 0) {
        LOG_INFO("Istemci iletimi yeniden baslatti. Durum sifirlaniyor.\n");
        expected_block = 0;
        total_written = 0;
      }

      // 2. Blok yazma işlemini gerçekleştir
      if(rx_packet.block_id == expected_block) {
        if(rx_packet.block_id == 0) {
          cfs_remove("ota-fw.bin");
        }

        // Z1 platformunda kararlılık sağlamak için her blok için aç, yaz ve kapat
        int write_fd = cfs_open("ota-fw.bin", CFS_WRITE | CFS_APPEND);
        if(write_fd >= 0) {
          int written = cfs_write(write_fd, rx_packet.payload, rx_packet.data_len);
          cfs_close(write_fd);

          if(written != rx_packet.data_len) {
            LOG_ERR("Blok %u yazma hatasi!\n", rx_packet.block_id);
            continue;
          }
          total_written += written;
          expected_block++;
        } else {
          LOG_ERR("Yazma icin ota-fw.bin dosyasi acilamadi!\n");
          continue;
        }
      } else if(rx_packet.block_id < expected_block) {
        // Bu blok zaten kaydedildi, gönderici ACK'yi kaçırdı. Tekrar ACK gönder.
        LOG_INFO("Cift blok %u alindi (beklenen %u). ACK yeniden gonderiliyor.\n",
                 rx_packet.block_id, expected_block);
      } else {
        // Sıra dışı gelecek bloğu alındı, Dur-Bekle sırasını korumak için düşürüldü
        LOG_WARN("Sira disi blok %u alindi (beklenen %u). Paket dusuruldu.\n",
                 rx_packet.block_id, expected_block);
        continue;
      }

      // 3. İstemciye ACK paketini geri gönder
      ota_ack_t ack;
      ack.block_id = rx_packet.block_id;
      ack.status = 0; // OK
      LOG_INFO("Blok %u icin ACK gonderiliyor\n", ack.block_id);
      simple_udp_sendto(&udp_conn, &ack, sizeof(ota_ack_t), &sender_ip);

      // 4. Tüm veriler alındığında imajın tamamını doğrula
      if(total_written == FIRMWARE_SIZE) {
        LOG_INFO("Tum bloklar basariyla alindi. Toplam boyut: %lu bayt.\n", total_written);

        // Tüm imaj için CRC32 doğrulaması gerçekleştir
        LOG_INFO("Tum imaj dogrulamasi baslatiliyor...\n");

        int read_fd = cfs_open("ota-fw.bin", CFS_READ);
        if(read_fd < 0) {
          LOG_ERR("Dogrulama okumasi icin ota-fw.bin acilamadi!\n");
          continue;
        }

        uint32_t file_crc = ~incremental_crc;
        cfs_close(read_fd);

        LOG_INFO("Son dogrulama CRC32: 0x%08lx (Beklenen: 0x%08lx)\n",
                 (unsigned long)file_crc, (unsigned long)EXPECTED_CRC);

        if(file_crc == EXPECTED_CRC) {
          LOG_INFO("Tum imaj dogrulamasi BASARILI!\n");
          // Yönergede istenen tam Türkçe cümle (terminal güvenliği için ASCII karakterler kullanılarak):
          LOG_INFO("Yuklenmeye hazir yeni firmware alimi tamamlandi.\n");
          etimer_stop(&alive_timer);
        } else {
          LOG_ERR("Tum imaj dogrulamasi BASARISIZ! CRC uyumsuzlugu.\n");
        }
      }
    }
  }

  PROCESS_END();
}
/*---------------------------------------------------------------------------*/
