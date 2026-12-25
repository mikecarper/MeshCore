#include "NativeUsb.h"
#include "MyMesh.h"
#include <helpers/MultiSerialInterface.h>
#if COMPANION_FEATURE_USB_MOTA_SOURCE
#include <helpers/ota/OtaContext.h>
#include <helpers/ota/FolderMotaStore.h>
#endif
#include "recovery/recovery.h"
#include <helpers/UsbDataLock.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/ring_buffer.h>

namespace {
const device *const port = DEVICE_DT_GET(DT_NODELABEL(cdc_acm_uart));
RING_BUF_DECLARE(tx, 4096);
RING_BUF_DECLARE(rx, 1024);
bool paused;
k_spinlock lock;
uint32_t host;
bool ready;

// Only the application thread produces bytes. Never wait for a stalled
// host in the radio loop. CDC FIFO operations belong to the UART callback.
bool openPort() {
  uint32_t dtr;
  return ready && !mesh::usbDataLocked() && host == mesh_usb_epoch() &&
         uart_line_ctrl_get(port, UART_LINE_CTRL_DTR, &dtr) == 0 && dtr;
}

void readyIrq(const device *dev, void *) {
  if (!uart_irq_update(dev)) return;
  // Device-next CDC only arms its first OUT transfer with RX IRQ enabled.
  // Apply backpressure rather than dropping bytes from length-prefixed frames.
  if (uart_irq_rx_ready(dev)) {
    const auto key = k_spin_lock(&lock);
    uint8_t *data;
    const uint32_t available = ring_buf_put_claim(&rx, &data, 256);
    if (available) {
      int n = uart_fifo_read(dev, data, available);
      uint32_t dtr = 0;
      bool accept = host == mesh_usb_epoch() &&
                    uart_line_ctrl_get(dev, UART_LINE_CTRL_DTR, &dtr) == 0 && dtr;
      ring_buf_put_finish(&rx, accept && n > 0 ? n : 0);
    } else {
      uart_irq_rx_disable(dev);
      paused = true;
    }
    k_spin_unlock(&lock, key);
  }
  if (!uart_irq_tx_ready(dev)) return;
  const auto key = k_spin_lock(&lock);
  uint8_t *data;
  const uint32_t available = ring_buf_get_claim(&tx, &data, 256);
  int sent = 0;
  if (available && host == mesh_usb_epoch()) {
    sent = uart_fifo_fill(dev, data, available);
  }
  ring_buf_get_finish(&tx, sent > 0 ? sent : 0);
  if (sent <= 0 || ring_buf_is_empty(&tx)) uart_irq_tx_disable(dev);
  k_spin_unlock(&lock, key);
}

class NativeCdc final : public Stream {
  uint8_t input[64];
  size_t first = 0, last = 0;
 public:
  void newHost(uint32_t epoch) {
    auto key = k_spin_lock(&lock);
    host = epoch;
    ring_buf_reset(&tx);
    ring_buf_reset(&rx);
    paused = false;
    k_spin_unlock(&lock, key);
    uart_irq_rx_enable(port);
    first = last = 0;
    clearWriteError();
  }
  int available() override {
    if (!openPort()) return 0;
    if (first == last) {
      const auto key = k_spin_lock(&lock);
      first = 0;
      last = ring_buf_get(&rx, input, sizeof(input));
      const bool resume = paused;
      paused = false;
      k_spin_unlock(&lock, key);
      if (resume) uart_irq_rx_enable(port);
    }
    return last - first;
  }
  int peek() override { return available() ? input[first] : -1; }
  int read() override { return available() ? input[first++] : -1; }
  void flush() override {}
  int availableForWrite() override {
    if (!openPort()) return 0;
    const auto key = k_spin_lock(&lock);
    int space = ring_buf_space_get(&tx);
    k_spin_unlock(&lock, key);
    return space;
  }
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *src, size_t len) override {
    if (!len || !openPort()) return 0;
    const auto key = k_spin_lock(&lock);
    size_t n = ring_buf_put(&tx, src, len);
    k_spin_unlock(&lock, key);
    if (n) uart_irq_tx_enable(port);
    if (n != len) setWriteError();
    return n;
  }
};
NativeCdc cdc;
}  // namespace

Stream& Serial = cdc;
namespace mesh {
Stream& usbLoggingPort() { return cdc; }
Stream& usbTerminalPort(bool) { return cdc; }
Stream& usbCompanionPort() { return cdc; }
Stream& usbMotaPort() { return cdc; }
bool hasPendingUsbTerminalOutput() {
  return openPort() && size_t(cdc.availableForWrite()) != ring_buf_capacity_get(&tx);
}
}

bool NativeUsb::start() {
  if (mesh::usbDataLocked() || !device_is_ready(port) ||
      uart_irq_callback_user_data_set(port, readyIrq, nullptr)) return false;
  session = mesh_usb_epoch();
  cdc.newHost(session);
#if COMPANION_FEATURE_USB_MOTA_SOURCE
  begin(cdc, "+++MESHCORE-TERM-START", "ota folder on");
#else
  begin(cdc, "+++MESHCORE-TERM-START");
#endif
  setConnectedCheck(openPort);
  enableFlowControl(true);
  ready = true;
  return true;
}

uint32_t NativeUsb::sessionGeneration() const { return mesh_usb_epoch(); }

#if COMPANION_FEATURE_USB_MOTA_SOURCE
void NativeUsb::startSeeder(MyMesh &mesh, MultiSerialInterface &routes) {
  restoreTerminal = mesh.isTerminalMode();
  resetHost(mesh, routes);
  setPassthroughMode(true);
  auto& source = mesh::ota::OtaContext::serialFolderSource();
  source.enableSharedTextControl();
  char reply[160] = {};
  mesh.handleLocalControlCommand("ota folder on", reply, sizeof(reply));
  serving = mesh::ota::ota_ctx().folder_active;
  if (serving) {
    static mesh::ota::FolderMotaStore capture(source);
    mesh::ota::ota_ctx().set_folder_dest(&capture, "USB");
  }
  cdc.printf("\r\n%s\r\n", reply);
  if (!serving && !source.hasPendingResponse()) {
    setPassthroughMode(restoreTerminal);
    if (restoreTerminal) mesh.enterTerminalMode();
  }
}

bool NativeUsb::serviceSeeder(MyMesh &mesh) {
  auto& source = mesh::ota::OtaContext::serialFolderSource();
  if (!serving && !source.hasPendingResponse()) return false;
  // A timed-out reply may arrive after the deadline. Its payload is never
  // a command, even if it contains the exact text of the stop token.
  static constexpr char stop[] = "ota folder off";
  for (int n = source.availableControlBytes(); n > 0; --n) {
    const int c = source.readControlByte();
    if (!serving && !source.hasPendingResponse()) break;
    if (c == mesh::ota::SerialMotaSource::RESPONSE_BYTE) continue;
    if (c < 0) break;
    if (!serving) continue;
    if (c == '\r' || c == '\n') {
      const bool detach = !discard && length == sizeof(stop) - 1;
      length = 0;
      discard = false;
      if (!detach) continue;
      char reply[160] = {};
      mesh.handleLocalControlCommand(stop, reply, sizeof(reply));
      cdc.printf("\r\n%s\r\n", reply);
      serving = false;
      break;
    }
    if (length < sizeof(stop) - 1 && c == stop[length]) ++length;
    else discard = true;
  }
  if (!serving && !source.hasPendingResponse()) {
    setPassthroughMode(restoreTerminal);
    if (restoreTerminal) mesh.enterTerminalMode();
  }
  return true;
}
#endif

void NativeUsb::resetHost(MyMesh &mesh, MultiSerialInterface &routes) {
#if COMPANION_FEATURE_USB_MOTA_SOURCE
  if (serving) mesh::ota::ota_ctx().disconnect_folder();
  serving = false;
  mesh::ota::OtaContext::serialFolderSource().resetSessionState();
#endif
  mesh.cancelSerialResponseStream(this);
  mesh.cancelSerialOperationsForRoute(this);
  routes.forgetReplyRouteForDisconnected(this);
  mesh.resetUsbHostSessionInput();
  if (mesh.isTerminalMode()) mesh.exitTerminalMode();
  setPassthroughMode(false);
  resetSessionState();
  length = 0;
  discard = false;
}

void NativeUsb::service(MyMesh &mesh, MultiSerialInterface &routes) {
  if (!ready) return;
  const auto epoch = mesh_usb_epoch();
  if (epoch != session) {
    resetHost(mesh, routes);
    session = epoch;
    cdc.newHost(epoch);
  }
  if (!openPort()) return;
#if COMPANION_FEATURE_USB_MOTA_SOURCE
  if (serviceSeeder(mesh)) return;
  if (takeSecondaryControlSequence()) {
    startSeeder(mesh, routes);
    return;
  }
#endif
  if (takeControlSequence()) {
    resetHost(mesh, routes);
    setPassthroughMode(true);
    mesh.enterTerminalMode();
  }
  if (!mesh.isTerminalMode()) return;
  // Process one command at a time. Drop a whole overlong or malformed
  // line so its tail cannot accidentally execute as another command.
  for (int remaining = cdc.available(); remaining > 0; --remaining) {
    int c = cdc.read();
    if (c < 0) break;
    if (c == '\r' || c == '\n') {
      if (discard) {
        mesh.printTerminalError("Invalid or overlong command\r\n");
      } else if (!length) {
        continue;
      } else {
        line[length] = 0;
#if COMPANION_FEATURE_USB_MOTA_SOURCE
        if (!strcmp(line, "ota folder on")) {
          startSeeder(mesh, routes);
          return;
        }
#endif
        if (!strcmp(line, "+++MESHCORE-TERM-STOP")) {
          resetHost(mesh, routes);
          return;
        }
        mesh.handleTerminalCommand(line);
      }
      length = 0;
      discard = false;
      cdc.print("> ");
      return;
    }
    if (discard) continue;
    if (c == 8 || c == 127) {
      if (length) --length;
    } else if ((c < 32 && c != '\t') || length == MaxLine) {
      discard = true;
    } else {
      line[length++] = static_cast<char>(c);
    }
  }
}
