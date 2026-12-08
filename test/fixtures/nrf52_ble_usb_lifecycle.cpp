
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <helpers/BleTxStallWatchdog.h>
#include <helpers/nrf52/SecuritySessionTimer.h>
#include <helpers/nrf52/BleRxFrameQueue.h>
#define NRF52_PLATFORM 1
#include <helpers/BluetoothTxPower.h>
#include <cstring>
#define BLE_CONN_HANDLE_INVALID 0xffff
#define BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION 0x13
#define BLE_GAP_SEC_STATUS_SUCCESS 0
#define BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE 2
#define BLE_HEALTH_CHECK_INTERVAL 10000
#define BLE_COMPANION_START_TIMEOUT_MS 15000
#define BLE_MIN_CONN_INTERVAL 12
#define BLE_MAX_CONN_INTERVAL 24
#define BLE_SLAVE_LATENCY 4
#define BLE_CONN_SUP_TIMEOUT 200
#define NRF_SUCCESS 0
#define NRF_ERROR_INVALID_STATE 8
#define COMPANION_FEATURE_BLE_MOTA_SOURCE 0
#define BLE_DEBUG_PRINTLN(...) do {} while(0)
#define meshBleTrace(...) do {} while(0)
static uint32_t clock_ms=100;
static bool physical_link=false;
static bool link_secured=true;
static unsigned disconnect_requests=0;
static uint16_t last_disconnect_handle=0xffff;
uint32_t millis(){return clock_ms;}
struct ble_gap_addr_t {};
struct ble_gap_conn_params_t {uint16_t min_conn_interval,max_conn_interval,slave_latency,conn_sup_timeout;};
static ble_gap_conn_params_t requested_connection_params{};
static uint16_t requested_connection_handle=BLE_CONN_HANDLE_INVALID;
struct BLEConnection {
 bool connected()const{return physical_link;}
 bool secured()const{return link_secured;}
 bool bonded()const{return true;}
 ble_gap_addr_t getPeerAddr()const{return {};}
};
struct {
 BLEConnection connection;
 int8_t tx_power=4;
 struct {
  bool running=false,auto_restart=false;
  unsigned payload_rebuilds=0;
  void clearData(){++payload_rebuilds;}
  void addFlags(unsigned){}
  void addTxPower(){}
  template<class Service> void addService(Service&){}
  void restartOnDisconnect(bool enabled){auto_restart=enabled;}
  bool stop(){running=false;return true;}
  bool start(unsigned){running=!physical_link;return running;}
  bool isRunning()const{return running;}
 } Advertising;
 bool setTxPower(int8_t power){tx_power=power;return true;}
 int8_t getTxPower()const{return tx_power;}
 BLEConnection* Connection(uint16_t handle){return physical_link&&handle==7?&connection:nullptr;}
 unsigned connected()const{return physical_link?1:0;}
} Bluefruit;
uint32_t sd_ble_gap_disconnect(uint16_t handle,uint8_t){++disconnect_requests;last_disconnect_handle=handle;return physical_link?NRF_SUCCESS:NRF_ERROR_INVALID_STATE;}
uint32_t sd_ble_gap_conn_param_update(uint16_t handle,const ble_gap_conn_params_t* params){
 requested_connection_handle=handle;
 requested_connection_params=*params;
 return NRF_SUCCESS;
}
struct SerialBLEInterface {
 struct Guard {};
 struct Frame {uint8_t len=0;uint8_t buf[176]={};};
 using RxQueueGuard=Guard;
 mesh_nrf52::BleRxFrameQueue<Frame,12,Guard> recv_queue;
 struct {void flush(){}} bleuart;
 bool _isEnabled=false,_isDeviceConnected=false,_bonded_only=false,_peer_address_valid=false;
 uint16_t _conn_handle=BLE_CONN_HANDLE_INVALID;
 uint32_t _last_health_check=0,_last_retry_attempt=0;
 std::atomic<bool> _tx_reset_pending{false},_pairingRequestPending{false},_companionDataSeen{false};
 std::atomic<bool> _advertisingSuppressed{false},_bondedOnlyRecoveryPending{false};
 uint8_t send_queue_len=0;
 uint16_t _tx_recovery_handle=BLE_CONN_HANDLE_INVALID;
 uint32_t _tx_recovery_generation=0;
 mesh::BleTxStallWatchdog _tx_stall_watchdog;
 mesh::BleDisconnectRecovery _tx_disconnect_recovery;
 SecuritySessionTimer _security_timer,_companion_start_timer;
 unsigned recovery_services=0,bond_removals=0,stealth_resets=0,successful_peers=0;
 void clearBuffers();void resetTxState();bool servicePendingTxReset();
 void enable();void disable();void disconnect();void loop();
 bool advertisingAllowed()const;bool isAdvertising()const;
 bool startAdvertising(const char*);bool isConnected()const;
 void configureAdvertisingData();
 bool isValidConnection(uint16_t,bool waiting=false)const;
 void recoverStalledTx(const char*,uint16_t handle=BLE_CONN_HANDLE_INVALID,uint32_t generation=0);
 void serviceTxRecovery(uint32_t);
 void serviceBondedOnlyTransition(){}
 bool removeStoredBondForPeer(const char*){++bond_removals;return false;}
 void requestBondedOnlyRecovery(const char*){++stealth_resets;}
 void noteSuccessfulConnection(const ble_gap_addr_t&){++successful_peers;}
 static ble_gap_conn_params_t connectionParams(uint16_t interval=0);
 static void onConnect(uint16_t);static void onSecured(uint16_t);static void onPairingComplete(uint16_t,uint8_t);static void onDisconnect(uint16_t,uint8_t);
};
static SerialBLEInterface* instance=nullptr;
@METHODS@


static void normal_session() {
 physical_link=false;disconnect_requests=0;clock_ms=100;
 SerialBLEInterface link;instance=&link;link.enable();
 physical_link=true;Bluefruit.Advertising.running=false;link.recv_queue.connect(7);
 SerialBLEInterface::onConnect(7);SerialBLEInterface::onSecured(7);
 assert(link.isConnected());
 assert(requested_connection_handle==7);
 assert(requested_connection_params.min_conn_interval==BLE_MIN_CONN_INTERVAL);
 assert(requested_connection_params.max_conn_interval==BLE_MAX_CONN_INTERVAL);
 assert(requested_connection_params.slave_latency==BLE_SLAVE_LATENCY);
 assert(requested_connection_params.conn_sup_timeout==BLE_CONN_SUP_TIMEOUT);
 clock_ms=15100;link.loop();
 assert(link._tx_disconnect_recovery.pending()&&disconnect_requests==1);
}
static void finish_disconnect(SerialBLEInterface& link) {
 physical_link=false;link.recv_queue.disconnect(7);
 SerialBLEInterface::onDisconnect(7,BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
 clock_ms+=11000;link.loop();
 assert(link._conn_handle==BLE_CONN_HANDLE_INVALID&&!link.isConnected());
 assert(Bluefruit.Advertising.running);
}
static void callback_crosses_disable_enable(bool delayed_security_only) {
 physical_link=false;disconnect_requests=0;clock_ms=100;
 SerialBLEInterface link;instance=&link;link.enable();
 physical_link=true;Bluefruit.Advertising.running=false;link.recv_queue.connect(7);
 if(delayed_security_only)SerialBLEInterface::onConnect(7);
 link.disable();clock_ms+=501;link.enable();
 if(!delayed_security_only)SerialBLEInterface::onConnect(7);
 SerialBLEInterface::onSecured(7);
 uint32_t generation=0;
 assert(link._isEnabled&&!link._isDeviceConnected&&physical_link);
 assert(!link.recv_queue.snapshot(7,generation)&&!link.isConnected());
 assert(disconnect_requests>=1&&last_disconnect_handle==7);
 link.loop();assert(link._tx_disconnect_recovery.pending());
 unsigned before=disconnect_requests;clock_ms+=999;link.loop();assert(disconnect_requests==before);
 clock_ms+=1;link.loop();assert(disconnect_requests==before+1);
 finish_disconnect(link);
}
static void reused_handle_and_late_disconnect() {
 physical_link=false;disconnect_requests=0;clock_ms=100;
 SerialBLEInterface link;instance=&link;link.enable();
 physical_link=true;link.recv_queue.connect(7);SerialBLEInterface::onConnect(7);SerialBLEInterface::onSecured(7);
 link.recv_queue.disconnect(7); // Raw disconnect invalidates the old epoch.
 link.recv_queue.connect(7); // A replacement physical connection reuses7.
 SerialBLEInterface::onConnect(7);SerialBLEInterface::onSecured(7);
 uint32_t generation;assert(link.recv_queue.snapshot(7,generation));
 SerialBLEInterface::Frame frame;frame.len=1;frame.buf[0]=0x42;
 assert(link.recv_queue.push(7,generation,frame)==decltype(link.recv_queue)::PushResult::Accepted);
 SerialBLEInterface::onDisconnect(7,BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
 assert(link._conn_handle==7&&link.isConnected()&&link.recv_queue.size()==1);
 SerialBLEInterface::onConnect(8); // A stale different handle cannot replace7.
 assert(last_disconnect_handle==8&&link._conn_handle==7&&link.isConnected());
}
static void closed_physical_link_cannot_block_advertising() {
 physical_link=false;disconnect_requests=0;clock_ms=100;
 SerialBLEInterface link;instance=&link;link.enable();link._conn_handle=7;
 Bluefruit.Advertising.running=false;link.loop();
 assert(link._conn_handle==BLE_CONN_HANDLE_INVALID&&Bluefruit.Advertising.running);
}
static void repeated_idle_usb_cycles_restore_advertising() {
 physical_link=false;clock_ms=100;SerialBLEInterface link;instance=&link;
 for(unsigned n=0;n<5;++n){link.enable();assert(Bluefruit.Advertising.running);link.disable();assert(!Bluefruit.Advertising.running);clock_ms+=501;}
 link.enable();assert(Bluefruit.Advertising.running);
}
static void restart_applies_saved_advertising_power() {
 physical_link=false;
 SerialBLEInterface link;instance=&link;
 link.enable();
 assert(mesh::bletx::advertisingPower().load()==4);
 constexpr uint8_t encoded=64+8;
 mesh::bletx::preference()=encoded;
 char reply[100];
 mesh::bletx::formatStatus(reply,sizeof(reply),encoded);
 assert(strstr(reply,"8 dBm | advertising 4 dBm (change pending)"));
 const unsigned rebuilds=Bluefruit.Advertising.payload_rebuilds;
 link.disable();
 assert(mesh::bletx::advertisingPower().load()==mesh::bletx::AdvertisingPowerUnknown);
 link.enable();
 assert(mesh::bletx::advertisingPower().load()==8);
 assert(Bluefruit.Advertising.payload_rebuilds==rebuilds+1);
 mesh::bletx::formatStatus(reply,sizeof(reply),encoded);
 assert(strstr(reply,"8 dBm | advertising 8 dBm")&&!strstr(reply,"pending"));
 link.disable();link._bonded_only=true;
 mesh::bletx::preference()=0;
 link.enable();
 assert(mesh::bletx::advertisingPower().load()==4);
 assert(Bluefruit.Advertising.payload_rebuilds==rebuilds+1);
}
static void authentication_failure_retains_bond_and_stealth() {
 physical_link=false;link_secured=true;disconnect_requests=0;clock_ms=100;
 SerialBLEInterface link;instance=&link;link.enable();link._bonded_only=true;
 physical_link=true;link.recv_queue.connect(7);SerialBLEInterface::onConnect(7);
 link_secured=false;
 SerialBLEInterface::onSecured(7);
 assert(disconnect_requests==1 && link.bond_removals==0 && link.stealth_resets==0);
 // A failed pairing must have the same preservation behavior.
 link.recv_queue.connect(7);SerialBLEInterface::onConnect(7);
 SerialBLEInterface::onPairingComplete(7, 5);
 assert(disconnect_requests==2 && link.bond_removals==0 && link.stealth_resets==0);
 // The same peer can next establish security and complete a new pairing.
 // Bluefruit owns key persistence; this callback test does not model flash.
 physical_link=false;link.recv_queue.disconnect(7);
 SerialBLEInterface::onDisconnect(7,BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION);
 link_secured=true;
 physical_link=true;link.recv_queue.connect(7);SerialBLEInterface::onConnect(7);
 SerialBLEInterface::onSecured(7);
 const unsigned prior=link.successful_peers;
 SerialBLEInterface::onPairingComplete(7,BLE_GAP_SEC_STATUS_SUCCESS);
 assert(link.isConnected() && link.successful_peers==prior+1);
 assert(link.bond_removals==0 && link.stealth_resets==0);
}
int main(){normal_session();callback_crosses_disable_enable(false);callback_crosses_disable_enable(true);
 reused_handle_and_late_disconnect();closed_physical_link_cannot_block_advertising();repeated_idle_usb_cycles_restore_advertising();
 authentication_failure_retains_bond_and_stealth();restart_applies_saved_advertising_power();}
