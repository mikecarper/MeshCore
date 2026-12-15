#if defined(ESP_PLATFORM) && defined(NETWORK_PREFER_ETHERNET)
#include <Arduino.h>
#include "Esp32SpiEthernet.h"
#include <driver/spi_master.h>
#include <esp_eth.h>
#include <esp_eth_netif_glue.h>
#include <esp_netif.h>
#include <esp_system.h>
#include <atomic>
#if defined(ETHERNET_USE_CH390)
#include <esp_eth_mac_ch390_arduino.h>
#include <esp_eth_phy_ch390_arduino.h>
#elif !defined(ETHERNET_USE_W5500) || !CONFIG_ETH_SPI_ETHERNET_W5500
#error "Select a supported SPI Ethernet controller"
#endif

// Initializes Arduino's shared network task and event handlers without starting STA.
extern bool tcpipInit();

namespace mesh { namespace lan {
namespace {
// S3 Arduino HSPI (SPI3) belongs to LoRa. SPI2 is wired to the RJ45 controller.
constexpr spi_host_device_t host = SPI2_HOST;
esp_eth_handle_t driver = nullptr;
esp_netif_t* netif = nullptr;
std::atomic<bool> running{false};

bool install() {
  if (!tcpipInit()) return false;
  esp_err_t irq = gpio_install_isr_service(ARDUINO_ISR_FLAG);
  if (irq != ESP_OK && irq != ESP_ERR_INVALID_STATE) return false;
  spi_bus_config_t bus = {};
  bus.miso_io_num = ETH_MISO_PIN;
  bus.mosi_io_num = ETH_MOSI_PIN;
  bus.sclk_io_num = ETH_SCLK_PIN;
  bus.quadwp_io_num = bus.quadhd_io_num = -1;
  if (spi_bus_initialize(host, &bus, SPI_DMA_CH_AUTO) != ESP_OK) return false;

  spi_device_interface_config_t device = {};
  device.clock_speed_hz = 20000000;
  device.spics_io_num = ETH_CS_PIN;
  device.queue_size = 20;
  eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
  eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
  phy_config.reset_gpio_num = -1;
  esp_eth_mac_t* mac = nullptr;
  esp_eth_phy_t* phy = nullptr;
#if defined(ETHERNET_USE_CH390)
  device.command_bits = 1;
  device.address_bits = 7;
  const auto spi_host = host;  // macro also uses this name for its designated initializer
  eth_ch390_config_t chip = ETH_CH390_DEFAULT_CONFIG(spi_host, &device);
  chip.int_gpio_num = ETH_INT_PIN;
  phy_config.phy_addr = 1;
  mac = esp_eth_mac_new_ch390_arduino(&chip, &mac_config);
  phy = esp_eth_phy_new_ch390_arduino(&phy_config);
#else
  device.command_bits = 16;
  device.address_bits = 8;
  spi_device_handle_t spi = nullptr;
  if (spi_bus_add_device(host, &device, &spi) == ESP_OK) {
    eth_w5500_config_t chip = ETH_W5500_DEFAULT_CONFIG(spi);
    chip.int_gpio_num = ETH_INT_PIN;
    phy_config.phy_addr = 1;
    mac = esp_eth_mac_new_w5500(&chip, &mac_config);
    phy = esp_eth_phy_new_w5500(&phy_config);
  }
#endif
  esp_eth_netif_glue_handle_t glue = nullptr;
  if (mac && phy) {
    esp_eth_config_t cfg = ETH_DEFAULT_CONFIG(mac, phy);
    if (esp_eth_driver_install(&cfg, &driver) == ESP_OK) {
      // Higher than STA (100). Existing Wi-Fi owners can stay associated
      // while lwIP moves new sockets to the cable and back on link loss.
      esp_netif_inherent_config_t base = ESP_NETIF_INHERENT_DEFAULT_ETH();
      base.route_prio = 120;
      esp_netif_config_t config = ESP_NETIF_DEFAULT_ETH();
      config.base = &base;
      uint8_t address[6];
      if (esp_read_mac(address, ESP_MAC_ETH) == ESP_OK &&
          esp_eth_ioctl(driver, ETH_CMD_S_MAC_ADDR, address) == ESP_OK) {
        netif = esp_netif_new(&config);
        if (netif) glue = esp_eth_new_netif_glue(driver);
        if (glue && esp_netif_attach(netif, glue) == ESP_OK) return true;
      }
    }
  }
  if (glue) esp_eth_del_netif_glue(glue);
  if (netif) esp_netif_destroy(netif);
  netif = nullptr;
  if (driver) esp_eth_driver_uninstall(driver);
  driver = nullptr;
  if (phy) phy->del(phy);
  if (mac) mac->del(mac);
#if defined(ETHERNET_USE_W5500)
  if (spi) spi_bus_remove_device(spi);
#endif
  spi_bus_free(host);
  return false;
}

esp_netif_ip_info_t addressInfo() {
  esp_netif_ip_info_t info = {};
  // A cached DHCP address can survive cable removal.
  if (running.load() && esp_netif_is_netif_up(netif))
    esp_netif_get_ip_info(netif, &info);
  return info;
}
} // namespace

bool begin(const char* hostname) {
  if (running.load()) return true;
  if (!driver && !install()) return false;
  if (hostname && *hostname) esp_netif_set_hostname(netif, hostname);
#if defined(ETHERNET_STATIC_IP) && defined(ETHERNET_STATIC_GATEWAY) && defined(ETHERNET_STATIC_SUBNET)
  // Preserve the M7's existing compile-time static address option.
  const esp_err_t stop = esp_netif_dhcpc_stop(netif);
  if (stop != ESP_OK && stop != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) return false;
  esp_netif_ip_info_t fixed = {};
  fixed.ip.addr = uint32_t(IPAddress(ETHERNET_STATIC_IP));
  fixed.gw.addr = uint32_t(IPAddress(ETHERNET_STATIC_GATEWAY));
  fixed.netmask.addr = uint32_t(IPAddress(ETHERNET_STATIC_SUBNET));
  if (esp_netif_set_ip_info(netif, &fixed) != ESP_OK) return false;
#if defined(ETHERNET_STATIC_DNS)
  esp_netif_dns_info_t dns = {};
  dns.ip.type = ESP_IPADDR_TYPE_V4;
  dns.ip.u_addr.ip4.addr = uint32_t(IPAddress(ETHERNET_STATIC_DNS));
  if (esp_netif_set_dns_info(netif, ESP_NETIF_DNS_MAIN, &dns) != ESP_OK) return false;
#endif
#endif
  running.store(esp_eth_start(driver) == ESP_OK);
  return running.load();
}

bool restart() {
  // Keep the attached netif, SPI device and event handlers across DHCP retries.
  if (running.exchange(false)) esp_eth_stop(driver);
  return begin();
}

bool connected() { return addressInfo().ip.addr != 0; }
IPAddress localIP() { return IPAddress(addressInfo().ip.addr); }
IPAddress gatewayIP() { return IPAddress(addressInfo().gw.addr); }
IPAddress subnetMask() { return IPAddress(addressInfo().netmask.addr); }
} }
#endif
