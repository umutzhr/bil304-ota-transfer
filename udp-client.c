/*
 * Ondokuz Mayıs Üniversitesi
 * BİL 304 - İşletim Sistemleri Dönem Ödevi
 * Hazırlayan: Umut Zehir (20060330)
 */
#include "contiki.h"
#include "net/routing/routing.h"
#include "random.h"
#include "net/netstack.h"
#include "net/ipv6/simple-udp.h"
#include "ota-metadata.h"
#include "firmware_data.h"
#include <stdint.h>
#include <inttypes.h>
#include <string.h>

#include "sys/node-id.h"
#include "sys/log.h"
#define LOG_MODULE "App"
#define LOG_LEVEL LOG_LEVEL_INFO

#define UDP_CLIENT_PORT	8765
#define UDP_SERVER_PORT	5678

#define BLOCK_SIZE      64
#define TIMEOUT_VAL     (CLOCK_SECOND * 1.5)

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
static process_event_t ota_ack_event;

/*---------------------------------------------------------------------------*/
PROCESS(udp_client_process, "UDP client");
AUTOSTART_PROCESSES(&udp_client_process);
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

  if(datalen == sizeof(ota_ack_t)) {
    ota_ack_t *ack = (ota_ack_t *)data;
    if(ack->status == 0) {
      LOG_INFO("Istemci blok %u icin ACK aldi\n", ack->block_id);
      process_post(&udp_client_process, ota_ack_event, (void *)(uintptr_t)ack->block_id);
    }
  } else {
    LOG_WARN("Beklenmeyen boyutta yanit alindi: %u\n", datalen);
  }
}
/*---------------------------------------------------------------------------*/
PROCESS_THREAD(udp_client_process, ev, data)
{
  static struct etimer timeout_timer;
  static uint16_t current_block = 0;
  static uint16_t total_blocks;
  static ota_packet_t packet;
  static uip_ipaddr_t dest_ipaddr;

  PROCESS_BEGIN();

  ota_ack_event = process_alloc_event();
  total_blocks = (FIRMWARE_SIZE + BLOCK_SIZE - 1) / BLOCK_SIZE;

  /* UDP bağlantısını başlat */
  simple_udp_register(&udp_conn, UDP_CLIENT_PORT, NULL,
                      UDP_SERVER_PORT, udp_rx_callback);

  /* Ağ hazır olana ve düğüm ID'si 2 olana kadar bekle */
  while(1) {
    static struct etimer wait_timer;
    etimer_set(&wait_timer, CLOCK_SECOND * 5);
    PROCESS_WAIT_EVENT_UNTIL(etimer_expired(&wait_timer));

    if(NETSTACK_ROUTING.node_is_reachable() &&
       NETSTACK_ROUTING.get_root_ipaddr(&dest_ipaddr)) {
      if(node_id == 2) {
        LOG_INFO("Ag erisilebilir! %u blokluk guvenilir OTA aktarimi baslatiliyor...\n", total_blocks);
        break;
      }
    } else {
      LOG_INFO("Ag henuz erisilebilir degil. Tekrar deneniyor...\n");
    }
  }

  /* Güvenilir Blok İletim Döngüsü */
  while(current_block < total_blocks) {
    // 1. Paketi oluştur
    packet.block_id = current_block;
    uint32_t offset = (uint32_t)current_block * BLOCK_SIZE;
    uint32_t remaining = FIRMWARE_SIZE - offset;
    packet.data_len = (remaining < BLOCK_SIZE) ? remaining : BLOCK_SIZE;

    // Blok verisini hex dizisinden kopyala
    memcpy(packet.payload, &firmware_data[offset], packet.data_len);

    // Yükün basit XOR checksum'ını hesapla
    uint8_t cksum = 0;
    int i;
    for(i = 0; i < packet.data_len; i++) {
      cksum ^= packet.payload[i];
    }
    packet.checksum = cksum;

    // 2. Paketi gönder
    LOG_INFO("Blok %u/%u gonderiliyor (boyut: %u, offset: %lu)\n", 
             current_block + 1, total_blocks, packet.data_len, offset);
    simple_udp_sendto(&udp_conn, &packet, sizeof(ota_packet_t), &dest_ipaddr);

    // 3. Yeniden iletim zamanlayıcısını ayarla
    etimer_set(&timeout_timer, TIMEOUT_VAL);

    // 4. ACK olayı veya zaman aşımı için bekle
    while(1) {
      PROCESS_WAIT_EVENT();

      if(ev == ota_ack_event) {
        uint16_t acked_block = (uint16_t)(uintptr_t)data;
        if(acked_block == current_block) {
          // Doğru blok ACK'lendi, bir sonraki bloğa geç
          current_block++;
          
          // Kuyrukların temizlenmesi için sonraki bloğu göndermeden önce 100ms bekle
          static struct etimer delay_timer;
          etimer_set(&delay_timer, CLOCK_SECOND / 10);
          PROCESS_WAIT_EVENT_UNTIL(etimer_expired(&delay_timer));
          
          break;
        }
      } else if(ev == PROCESS_EVENT_TIMER && data == &timeout_timer) {
        // Zaman aşımı süresi doldu, bloğu yeniden gönder
        LOG_INFO("Blok %u icin zaman asimi! Yeniden gonderiliyor...\n", current_block);
        simple_udp_sendto(&udp_conn, &packet, sizeof(ota_packet_t), &dest_ipaddr);
        etimer_set(&timeout_timer, TIMEOUT_VAL);
      }
    }
  }

  LOG_INFO("OTA Aktarimi tamamlandi! %u blok basariyla gonderildi.\n", total_blocks);

  PROCESS_END();
}
/*---------------------------------------------------------------------------*/
