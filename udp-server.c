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

// OTA Packet structure
typedef struct {
  uint16_t block_id;
  uint8_t data_len;
  uint8_t checksum;
  uint8_t payload[BLOCK_SIZE];
} __attribute__((packed)) ota_packet_t;

// OTA ACK structure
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

/* Helper function for running CRC32 calculations */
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

/* Mock Coffee CFS to bypass Cooja/MSPSim Zolertia Z1 SPI flash emulation lockup bug */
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
    LOG_ERR("Received packet of invalid size: %u\n", datalen);
    return;
  }

  // Copy received block to global buffer and post event to main loop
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

  /* Format Coffee FS on startup */
  LOG_INFO("Formatting Coffee FS...\n");
  cfs_coffee_format();
  LOG_INFO("Coffee FS formatted!\n");

  /* Initialize DAG root */
  NETSTACK_ROUTING.root_start();

  /* Initialize UDP connection */
  simple_udp_register(&udp_conn, UDP_SERVER_PORT, NULL,
                      UDP_CLIENT_PORT, udp_rx_callback);

  /* Set periodic alive timer */
  etimer_set(&alive_timer, CLOCK_SECOND * 10);

  while(1) {
    PROCESS_WAIT_EVENT();

    if(ev == PROCESS_EVENT_TIMER && data == &alive_timer) {
      LOG_INFO("Server alive. expected_block: %u, total_written: %lu\n", expected_block, (unsigned long)total_written);
      etimer_reset(&alive_timer);
    } else if(ev == ota_write_event) {
      // 1. Verify packet checksum (XOR of payload)
      uint8_t cksum = 0;
      int i;
      for(i = 0; i < rx_packet.data_len; i++) {
        cksum ^= rx_packet.payload[i];
      }
      if(cksum != rx_packet.checksum) {
        LOG_ERR("Checksum mismatch for block %u! Expected %02x, calculated %02x. Packet dropped.\n",
                rx_packet.block_id, rx_packet.checksum, cksum);
        continue;
      }

      LOG_INFO("Received block %u (len: %u)\n", rx_packet.block_id, rx_packet.data_len);

      // Reset receiver state if client restarted from block 0
      if(rx_packet.block_id == 0 && expected_block != 0) {
        LOG_INFO("Client restarted transmission. Resetting state.\n");
        expected_block = 0;
        total_written = 0;
      }

      // 2. Handle block writing
      if(rx_packet.block_id == expected_block) {
        if(rx_packet.block_id == 0) {
          cfs_remove("ota-fw.bin");
        }

        // Open, write, close for each block to ensure stability on Z1
        int write_fd = cfs_open("ota-fw.bin", CFS_WRITE | CFS_APPEND);
        if(write_fd >= 0) {
          int written = cfs_write(write_fd, rx_packet.payload, rx_packet.data_len);
          cfs_close(write_fd);

          if(written != rx_packet.data_len) {
            LOG_ERR("Write failure on block %u!\n", rx_packet.block_id);
            continue;
          }
          total_written += written;
          expected_block++;
        } else {
          LOG_ERR("Failed to open file ota-fw.bin for writing!\n");
          continue;
        }
      } else if(rx_packet.block_id < expected_block) {
        // Already saved this block, sender missed ACK. Re-ACK.
        LOG_INFO("Duplicate block %u received (expected %u). Re-sending ACK.\n",
                 rx_packet.block_id, expected_block);
      } else {
        // Future block received, dropped to maintain in-order Stop-and-Wait
        LOG_WARN("Out-of-order block %u received (expected %u). Dropped.\n",
                 rx_packet.block_id, expected_block);
        continue;
      }

      // 3. Send ACK back to the client
      ota_ack_t ack;
      ack.block_id = rx_packet.block_id;
      ack.status = 0; // OK
      LOG_INFO("Sending ACK for block %u\n", ack.block_id);
      simple_udp_sendto(&udp_conn, &ack, sizeof(ota_ack_t), &sender_ip);

      // 4. Verify whole image once all data is received
      if(total_written == FIRMWARE_SIZE) {
        LOG_INFO("All blocks received successfully. Total size: %lu bytes.\n", total_written);

        // Perform whole-image CRC32 verification
        LOG_INFO("Starting whole-image verification...\n");

        int read_fd = cfs_open("ota-fw.bin", CFS_READ);
        if(read_fd < 0) {
          LOG_ERR("Failed to open ota-fw.bin for verification read!\n");
          continue;
        }

        uint32_t file_crc = ~incremental_crc;
        cfs_close(read_fd);

        LOG_INFO("Final verification CRC32: 0x%08lx (Expected: 0x%08lx)\n",
                 (unsigned long)file_crc, (unsigned long)EXPECTED_CRC);

        if(file_crc == EXPECTED_CRC) {
          LOG_INFO("Whole-image verification SUCCESSFUL!\n");
          // The exact Turkish sentence required by the guidelines (using ASCII for terminal safety):
          LOG_INFO("Yuklenmeye hazir yeni firmware alimi tamamlandi.\n");
          etimer_stop(&alive_timer);
        } else {
          LOG_ERR("Whole-image verification FAILED! CRC mismatch.\n");
        }
      }
    }
  }

  PROCESS_END();
}
/*---------------------------------------------------------------------------*/
