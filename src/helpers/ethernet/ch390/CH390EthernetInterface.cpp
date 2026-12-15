#include "CH390EthernetInterface.h"

bool CH390EthernetInterface::begin() {
  // The shared driver retries failed initialization and late DHCP in loop().
  beginInfrastructureLan();
  return true;
}

int CH390EthernetInterface::available() {
  return client.available();
}

int CH390EthernetInterface::read() {
  return client.read();
}

size_t CH390EthernetInterface::write(const uint8_t *buf, size_t size) {
  return client.write(buf, size);
}

bool CH390EthernetInterface::isConnected() const {
  return isEnabled() && _isConnected;
}

void CH390EthernetInterface::disconnectClient() {
  _isConnected = false;
  client.stop();
}

void CH390EthernetInterface::loop() {
  if (!isEnabled()) return;
  // Never expose the wired serial transport on the setup AP or Wi-Fi.
  const IPAddress ip = wiredLanReady() ? activeNetworkLink().localIP() : IPAddress();
  if (ip != _bound) {
    if (_isConnected) {
      disconnectClient();
      onClientDisconnected();
    }
    server.end();
    _bound = ip;
    _retry_at = 0;
  }
  if (!static_cast<uint32_t>(ip)) return;
  if (!server) {
    if (_retry_at && static_cast<int32_t>(millis() - _retry_at) < 0) return;
    server = WiFiServer(ip, ETHERNET_TCP_PORT);
    server.begin();
    _retry_at = millis() + 5000;
    if (!server) {
      server.end();
      return;
    }
  }
  if (_isConnected && !client.connected()) {
    _isConnected = false;
    onClientDisconnected();
  }
  
  if (server.hasClient()) {
    auto newClient = server.available();
    if (newClient) {
      IPAddress remoteIp = newClient.remoteIP();
      uint16_t remotePort = newClient.remotePort();
      ETHERNET_DEBUG_PRINTLN("New client accepted %u.%u.%u.%u:%u", remoteIp[0], remoteIp[1], remoteIp[2], remoteIp[3], remotePort);
      disconnectClient();
      onClientConnected((uint32_t)remoteIp);
      // The old owner's producers are cancelled before the new socket can
      // become visible to the serial manager or receive any queued replies.
      client = newClient;
    }
  }

  _isConnected = client.connected();
  if (!_isConnected) onClientDisconnected();

}
