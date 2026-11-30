#ifndef AsyncElegantOTA_h
#define AsyncElegantOTA_h

#warning AsyncElegantOTA library is deprecated, Please consider moving to newer ElegantOTA library which now comes with an Async Mode. Learn More: https://docs.elegantota.pro/async-mode/ 

#include "Arduino.h"
#include "stdlib_noniso.h"
#include <atomic>

#if defined(ESP8266)
    #include "ESP8266WiFi.h"
    #include "ESPAsyncTCP.h"
    #include "flash_hal.h"
    #include "FS.h"
#elif defined(ESP32)
    #include "WiFi.h"
    #include "AsyncTCP.h"
    #include "Update.h"
#endif

#include "Hash.h"
#include "ESPAsyncWebServer.h"
#include "FS.h"

#if defined(ESP32) && defined(MESH_COMPACT_ELEGANT_OTA) && MESH_COMPACT_ELEGANT_OTA
  // Keep the full AsyncElegantOTA upload protocol; only its page is smaller.
  #include <helpers/esp32/StaticHtml.h>
  #define ELEGANT_HTML MESH_HTML_ELEGANT_OTA_COMPACT
  #define ELEGANT_HTML_SIZE MESH_HTML_ELEGANT_OTA_COMPACT_LEN
#else
  #include "elegantWebpage.h"
#endif


class AsyncElegantOtaClass{

    public:
        void
            setID(const char* id),
            begin(AsyncWebServer *server, const char* username = "", const char* password = ""),
            loop(),
            restart();

        // Stop admission atomically with upload ownership. Existing GET
        // responses may drain while the containing listener is stopped.
        bool setEnabled(bool enabled);
        // Opt in only after the role has published its confirmed runtime
        // credential. Legacy migration callers retain their explicit policy.
        void useManagementPassword() { _managementPassword = true; }
        bool authenticateRequest(AsyncWebServerRequest* request,
                                 uint32_t* generation = nullptr);
        bool restartArmed(uint32_t& armed_ms, bool& client_closed) const;

    private:
        AsyncWebServer *_server;
        // Upload ownership is confined to the AsyncTCP task.
        AsyncWebServerRequest *_uploadRequest = nullptr;
        static const uint32_t UPLOAD_IDLE_TIMEOUT_SECONDS = 60;
        // Written on the AsyncTCP task, read on the main loop.
        std::atomic<bool> _restartPending{false};
        std::atomic<bool> _restartClientClosed{false};
        std::atomic<uint32_t> _restartArmedMs{0};

        void armDeferredRestart();

        String getID();

        String _id = getID();
        String _username = "";
        String _password = "";
        bool _authRequired = false;
        bool _managementPassword = false;

};

extern AsyncElegantOtaClass AsyncElegantOTA;

#endif
