"""Execute primary CLI transactions through real parsers and preference images."""
from pathlib import Path
import os
import re
import shutil
import subprocess
import tempfile
import unittest

from test_companion_preferences_transaction import HARNESS as PREFERENCES_HARNESS
from test_companion_preferences_transaction import esp_recovery_helpers
from test_radio_profile_spiffs_missing import STAT_HEADER
from test_replay_reset_integration import extract_braced

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r'''
#include <helpers/RadioProfileCLI.h>
#include <helpers/BaseSerialInterface.h>
#include <helpers/RadioMaintenanceCLI.h>
#include <helpers/TempRadioReplyBarrier.h>
#include <helpers/TxtDataHelpers.h>
#include <helpers/radiolib/RXPowerSaving.h>
#include <helpers/esp32/PowerTestControls.h>
#include "companion_fleet_dispatch.h"
#include "battery_calibration_cli_stub.h"
#include "usb_mode_console.h"
#include <sys/stat.h>
#include <limits>
#define constrain(value,low,high) ((value)<(low)?(low):((value)>(high)?(high):(value)))
// The production SPIFFS metadata syscall sees the same mounted filesystem as
// the File peripheral. The standalone header keeps this fake away from libc.
static MemoryFS* profile_metadata_fs = nullptr;
static bool profile_metadata_error = false;
static unsigned profile_metadata_probes = 0;
static unsigned fast_metadata_probes = 0;
static bool isProfileMetadataPath(const char* path) {
  for (const char* expected : {"/spiffs/radio_profiles", "/spiffs/radio_profiles.bak",
      "/spiffs/radio_profiles.tmp", "/spiffs/radio_profiles.reply",
      "/spiffs/radio_fast", "/spiffs/radio_fast.bak", "/spiffs/radio_fast.tmp"}) {
    if (!strcmp(path, expected)) return true;
  }
  return false;
}
int stat(const char* path, struct stat* info) {
  assert(profile_metadata_fs && isProfileMetadataPath(path));
  ++profile_metadata_probes;
  if (!strncmp(path, "/spiffs/radio_fast", 18)) ++fast_metadata_probes;
  if (profile_metadata_error) { errno = EIO; return -1; }
  if (!profile_metadata_fs->exists(path + 7)) { errno = ENOENT; return -1; }
  info->st_mode = 0100000;
  return 0;
}
struct Clock : mesh::RTCClock {
  uint32_t getCurrentTime() override { return 1700000000; }
  void setCurrentTime(uint32_t) override {}
};
struct Radio : mesh::Radio {
  bool maintenance_pending=false;
  bool isAGCMaintenancePending() const override { return maintenance_pending; }
  mesh::RadioProfiles p;
  Radio() { p.primary.freq=909.5f; p.primary.bw=62.5f; p.primary.sf=7; p.primary.cr=5; }
  mesh::RadioProfiles* profiles() override { return &p; }
  const mesh::RadioProfiles* profiles() const override { return &p; }
  bool validateProfile(const mesh::RadioProfileParams& v) const override {
    return mesh::RadioProfiles::valid(v) && v.bw<=500;
  }
  uint16_t profilePreamble(uint8_t profile) const override { return p.preamble(profile,32); }
  int recvRaw(uint8_t*,int) override { return 0; }
  uint32_t getEstAirtimeFor(int) override { return 10; }
  float packetScore(float,int) override { return 0; }
  bool startSendRaw(const uint8_t*,int) override { return true; }
  bool isSendComplete() override { return true; }
  void onSendFinished() override {}
  bool isInRecvMode() const override { return true; }
};
struct Sensors { double node_lat=0,node_lon=0; } sensors;
struct BatteryBoard { const char* getManufacturerName() const {return "test_board";} } board;
// Morse dispatch is independently executable in its own shared-handler suite;
// this legacy fixture keeps that optional branch inactive for tuple rollback.
namespace mesh {
template<typename... Args> bool handleMorseReplyCommand(Args&&...) { return false; }
template<typename... Args> bool handleMorseCommand(Args&&...) { return false; }
}
@COMMAND_FILTER@
struct MyMesh : CompanionFleetFixture {
  mesh::TempRadioReplyBarrier _primary_radio_reply;
  bool _primary_radio_blocked=false,_primary_radio_reply_admission=false;

  enum class RadioSettingResult {Saved,RadioRejected,SaveFailed,SaveUnconfirmed};
  static const char* radioSettingReply(RadioSettingResult result);
  bool _radio_available=true,saved_radio_apply_pending=false;
  uint32_t radio_apply_retry_at=0;
  uint8_t radio_apply_failures=0;
  void queueSavedRadioApply();
  RadioSettingResult applyAndSaveRadioParams(float,float,uint8_t,uint8_t,uint8_t,uint16_t,bool=false);
  bool isValidClientRepeatFreq(uint32_t khz) const {return khz==918000;}
  mesh::RadioParamApplyResult tryApplyRadioParams(float f,float bw,uint8_t sf,uint8_t cr) {
    radio.p.primary.freq=f;radio.p.primary.bw=bw;radio.p.primary.sf=sf;radio.p.primary.cr=cr;
    return mesh::RadioParamApplyResult::APPLIED;
  }
  bool applySavedRadioParams() {return tryApplyRadioParams(_prefs.freq,_prefs.bw,_prefs.sf,_prefs.cr)==mesh::RadioParamApplyResult::APPLIED;}
  struct NoMorseReply {} _morse_reply;
  uint8_t self_id = 0; // Signing is unreachable in this radio-only fixture.
  CompanionNodePrefs _prefs;
  DataStore store;
  DataStore* _store=&store;
  MemoryFS profile_fs;
  Radio radio;
  Radio* _radio=&radio;
  BaseSerialInterface* _serial=nullptr;
  Clock clock;
  mesh::RadioProfileCLI _radio_profiles;
  // Preset slots are parsed by test_radio_presets; nothing here names one.
  struct NoRadioPresets { bool handle(const char*,char*,size_t,bool){return false;} } _radio_presets;
  char reply[160]={};
  MyMesh() {
    _prefs.freq=909.5f; _prefs.bw=62.5f; _prefs.sf=7; _prefs.cr=5;
    _prefs.airtime_factor=1; _prefs.rx_ps_level=1; _prefs.rx_ps_preamble=16;
    _prefs.rx_ps_rx_us=3000; _prefs.rx_ps_sleep_us=4000;
    profile_metadata_fs=&profile_fs;
    _radio_profiles.begin(&profile_fs,&radio,&clock);
    assert(_radio_profiles.savePrimaryPreamble(48));
    assert(savePrefs());
  }
  @SAVE_PREFS@
  void bootSanitize() { @COMPANION_SANITIZE@ }
  int binary_result=-1;
  void writeOKFrame() { binary_result=0; }
  void writeErrFrame(int code) { binary_result=code; }
  void setRadioFrame(const uint8_t* cmd_frame,size_t len) {
    constexpr uint8_t CMD_SET_RADIO_PARAMS=11;
    constexpr int ERR_CODE_ILLEGAL_ARG=1,ERR_CODE_FILE_IO_ERROR=2;
    @BINARY_SET_RADIO@
  }
  bool handleCommand(const char*,uint32_t,char*);
  const char* command(const char* value,uint32_t timestamp=0) {
    profile_metadata_fs=&profile_fs;
    memset(reply,0,sizeof(reply));
    assert(handleCommand(value,timestamp,reply));
    assert(memchr(reply,0,sizeof(reply)));
    return reply;
  }
  void loadSaved(CompanionNodePrefs& loaded) {
    double lat=0,lon=0;
    assert(store.loadPrefs(loaded,lat,lon));
  }
  uint16_t rebootPreamble() {
    profile_metadata_fs=&profile_fs;
    Radio reboot_radio;mesh::RadioProfileCLI reboot_cli;
    reboot_cli.begin(&profile_fs,&reboot_radio,&clock);
    return reboot_cli.primaryPreamble();
  }
  void expectOriginal() {
    assert(_prefs.freq==909.5f && _prefs.bw==62.5f && _prefs.sf==7 && _prefs.cr==5);
    assert(_prefs.rx_ps_rx_us==3000 && _prefs.rx_ps_sleep_us==4000);
    assert(_radio_profiles.primaryPreamble()==48 && rebootPreamble()==48);
    CompanionNodePrefs loaded;loadSaved(loaded);
    assert(loaded.freq==909.5f && loaded.bw==62.5f && loaded.sf==7 && loaded.cr==5);
  }
};
@DISPATCH@
// CommonCLI's infrastructure roles share the same accepted duty-cycle range.
// Extract their actual setter and boot sanitization, with only storage mocked.
struct Infrastructure {
  struct Prefs { float airtime_factor=1,freq=909.5f,bw=62.5f;uint8_t sf=7,cr=5; } prefs;
  Prefs* _prefs=&prefs;
  uint8_t image[sizeof(float)]={};
  void savePrefs() { memcpy(image,&prefs.airtime_factor,sizeof(float)); }
  void command(const char* config,char* reply) { @INFRA_SETTER@ }
  void radioCommand(char* reply) { @INFRA_RADIO@ }
  void reboot() { memcpy(&prefs.airtime_factor,image,sizeof(float));@INFRA_SANITIZE@ }
};
static bool error(const char* reply) { return strstr(reply,"Error") || strstr(reply,"ERROR"); }
int main() {
  unsigned checks=0;
  {
    MyMesh m;
    assert(!strcmp(m.command("xy|get usb.raw.max"),"xy|> 176"));
    assert(!strncmp(m.command("xy|get usb.raw.max",1),"xy|ERR",6));
    const auto profile=m.profile_fs.files["/radio_profiles"];
    const auto prefs=m.store.fs.files["/new_prefs"];
    m.radio.maintenance_pending=true;
    assert(!strcmp(m.command("ab|set radio 915,125,8,6,32"),
      "ab|Error: radio maintenance pending; retry shortly"));
    assert(m.profile_fs.files["/radio_profiles"]==profile);
    assert(m.store.fs.files["/new_prefs"]==prefs);
    assert(m.radio.p.primary.freq==909.5f&&m.radio.p.primary.bw==62.5f);
    m.expectOriginal();
    m.radio.maintenance_pending=false;
    assert(!error(m.command("set radio 915,125,8,6,32")));
    ++checks;
  }
  // The shared CLI probes both stores at startup. Match only their actual
  // committed, rollback and staging names, rather than accepting any prefix.
  for (const char* path : {"/spiffs/radio_profiles", "/spiffs/radio_profiles.bak",
      "/spiffs/radio_profiles.tmp", "/spiffs/radio_profiles.reply",
      "/spiffs/radio_fast", "/spiffs/radio_fast.bak", "/spiffs/radio_fast.tmp"})
    assert(isProfileMetadataPath(path));
  for (const char* path : {"/spiffs/radio_profiles_extra", "/spiffs/radio_fast_extra",
      "/spiffs/radio_fast.reply", "/radio_profiles", "/spiffs/new_prefs"})
    assert(!isProfileMetadataPath(path));
  // App radio settings require exactly the upstream four-field CSV, even
  // with an explicit preamble or an active temporary/secondary profile.
  for(uint32_t timestamp:{0U,1700000000U})for(uint16_t preamble:{0U,48U}) {
    MyMesh m;assert(m._radio_profiles.savePrimaryPreamble(preamble));
    m.radio.p.primary.freq=915;m.radio.p.primary.preamble=96;
    m.radio.p.primary_temporary=true;
    m.radio.p.secondary.params={916,125,64,8,6};
    m.radio.p.secondary.mode=mesh::RadioProfileMode::RxTx;
    const char* reply=m.command("get radio",timestamp);
    assert(!strcmp(reply,"> 909.5,62.5,7,5"));
    assert(m._radio_profiles.primaryPreamble()==preamble);
    Infrastructure infra;char infrastructure_reply[160]={};
    infra.radioCommand(infrastructure_reply);
    assert(!strcmp(infrastructure_reply,reply));++checks;
  }
  // The outer profile validator accepts 125.005, but CommonRadioPrefs rejects
  // it. Rejection must preserve both on-disk images, even with a dirty adapter.
  for(uint32_t timestamp:{0U,1700000000U})for(bool dirty:{false,true}) {
    for(const char* command:{"set radio 915,125.005,7,5,32",
        "set radio 915,125,13,5,32", "set radio 149,125,7,5,32",
        "set radio 915,125,7,5,7", "set radio 915,125,7,5,32,extra",
        "set radio 915,nan,7,5,32"}) {
      MyMesh m;const auto profile=m.profile_fs.files["/radio_profiles"];
      const auto prefs=m.store.fs.files["/new_prefs"];
      if(dirty)m._prefs.getRadioPrefs()->markDirty();
      assert(error(m.command(command,timestamp)));
      assert(m.profile_fs.files["/radio_profiles"]==profile);
      assert(m.store.fs.files["/new_prefs"]==prefs);m.expectOriginal();++checks;
    }
  }
  // Profile-store write failure must roll back the accepted in-memory tuple;
  // preference-store failure must also restore the previously saved preamble.
  for(bool profile_failure:{false,true}) {
    MyMesh m;const auto profile=m.profile_fs.files["/radio_profiles"];
    const auto prefs=m.store.fs.files["/new_prefs"];
    m.profile_fs.fail_write=profile_failure;m.store.fs.fail_write=!profile_failure;
    assert(error(m.command("set radio 915,125,8,6,32")));
    assert(m.profile_fs.files["/radio_profiles"]==profile);
    assert(m.store.fs.files["/new_prefs"]==prefs);
    m.profile_fs.fail_write=m.store.fs.fail_write=false;
    m.expectOriginal();assert(!m._prefs.isDirty());
    assert(saveUnrelated(m));m.expectOriginal();++checks;
  }
  for(const char* command:{"set radio 915,125,8,6,32", "zz|set radio 915,125.0005,8,6,32"}) {
    MyMesh m;assert(!error(m.command(command)));
    assert(m.rebootPreamble()==32 && !m._prefs.isDirty());
    CompanionNodePrefs loaded;m.loadSaved(loaded);
    assert(loaded.freq==915 && loaded.sf==8 && loaded.cr==6);
    assert(fabsf(loaded.bw-125)<0.001f);++checks;
  }
  for(uint32_t timestamp:{0U,1700000000U}) {
    MyMesh m;assert(!error(m.command("set radio 915,500,12,4,32",timestamp)));
    CompanionNodePrefs loaded;m.loadSaved(loaded);
    assert(loaded.cr==4 && loaded.sf==12 && loaded.bw==500);
    m._prefs=loaded;m.bootSanitize();assert(m._prefs.cr==4);++checks;
  }
  for(uint8_t cr:{uint8_t(3),uint8_t(4),uint8_t(8),uint8_t(9)}) {
    MyMesh m;uint8_t frame[12]={11};uint32_t f=915000,bw=500000;
    memcpy(frame+1,&f,4);memcpy(frame+5,&bw,4);frame[9]=12;frame[10]=cr;
    m.setRadioFrame(frame,sizeof(frame));
    if(cr>=4&&cr<=8) {
      assert(m.binary_result==0);CompanionNodePrefs loaded;m.loadSaved(loaded);
      assert(loaded.cr==cr && loaded.sf==12 && loaded.bw==500);
    } else {assert(m.binary_result==1);m.expectOriginal();}
    ++checks;
  }
  { // Enable on the app preset, retune locally, then resave from an older client.
    MyMesh m;uint8_t frame[12]={11};uint32_t khz=918000,bw=125000;
    memcpy(frame+1,&khz,4);memcpy(frame+5,&bw,4);
    frame[9]=7;frame[10]=5;frame[11]=1;
    m.setRadioFrame(frame,sizeof(frame));assert(m.binary_result==0);
    assert(!error(m.command("set radio 910.525,62.5,8,6,32")));
    CompanionNodePrefs boot;m.loadSaved(boot);
    assert(boot.client_repeat && boot.freq==910.525f && boot.bw==62.5f && boot.sf==8 && boot.cr==6);
    assert(m.rebootPreamble()==32);
    khz=910525;memcpy(frame+1,&khz,4);
    m.setRadioFrame(frame,11);assert(m.binary_result==0);
    m.loadSaved(boot);assert(boot.client_repeat && boot.freq==910.525f && boot.bw==125);
    frame[11]=0;m.setRadioFrame(frame,sizeof(frame));assert(m.binary_result==0);
    frame[11]=1;m.setRadioFrame(frame,sizeof(frame));assert(m.binary_result==1);
    m.loadSaved(boot);assert(!boot.client_repeat && boot.freq==910.525f);
    ++checks;
  }
  { // Omitted suffix intentionally restores the automatic preamble.
    MyMesh m;assert(!error(m.command("set radio 915,125,8,6")));
    assert(m.rebootPreamble()==0);++checks;
  }
  for(float duty:{1.0f,2.5f,9.9f,10.0f,100.0f}) {
    MyMesh m;char command[64];snprintf(command,sizeof(command),"set dutycycle %.1f",double(duty));
    assert(!error(m.command(command)));const float factor=m._prefs.airtime_factor;
    assert(fabsf(factor-(100/duty-1))<0.0001f);
    CompanionNodePrefs loaded;m.loadSaved(loaded);assert(loaded.airtime_factor==factor);
    MyMesh reboot;reboot.store.fs.files=m.store.fs.files;
    reboot.loadSaved(reboot._prefs);reboot.bootSanitize();
    assert(reboot._prefs.airtime_factor==factor);
    char expected[32];snprintf(expected,sizeof(expected),"> %.1f%%",double(duty));
    assert(!strcmp(reboot.command("get dutycycle"),expected));
    Infrastructure infra;char reply[160]={};infra.command(command+4,reply);
    assert(!error(reply));infra.prefs.airtime_factor=1;infra.reboot();
    assert(infra.prefs.airtime_factor==factor);++checks;
  }
  for(float invalid:{-1.0f,1000.0f,std::numeric_limits<float>::infinity(),
      std::numeric_limits<float>::quiet_NaN()}) {
    MyMesh m;m._prefs.airtime_factor=invalid;m.bootSanitize();
    const float expected=!isfinite(invalid)?1:(invalid<0?0:99);
    assert(m._prefs.airtime_factor==expected);
    Infrastructure infra;infra.prefs.airtime_factor=invalid;infra.savePrefs();infra.reboot();
    assert(infra.prefs.airtime_factor==expected);++checks;
  }
  for(const char* command:{"set dutycycle 0.9","set dutycycle 100.1","set dutycycle nan","set af 99"}) {
    MyMesh m;const auto prefs=m.store.fs.files["/new_prefs"];
    assert(error(m.command(command)));assert(m.store.fs.files["/new_prefs"]==prefs);
    assert(m._prefs.airtime_factor==1);++checks;
  }
  { // Unreadable metadata must protect the existing committed profile image.
    MyMesh m;
    const auto files=m.profile_fs.files;
    Radio reboot_radio;mesh::RadioProfileCLI reboot_cli;
    profile_metadata_error=true;
    reboot_cli.begin(&m.profile_fs,&reboot_radio,&m.clock);
    assert(!reboot_cli.savePrimaryPreamble(32));
    assert(m.profile_fs.files==files);
    profile_metadata_error=false;
    m.expectOriginal();++checks;
  }
  assert(profile_metadata_probes>0);
  assert(fast_metadata_probes>0);
  printf("%u production primary-radio persistence scenarios passed\n",checks);
}
'''


def production_primary_radio_harness():
    companion = (ROOT/'examples/companion_radio/MyMesh.cpp').read_text(encoding='utf-8')
    header = (ROOT/'examples/companion_radio/MyMesh.h').read_text(encoding='utf-8')
    infra = (ROOT/'src/helpers/CommonCLI.cpp').read_text(encoding='utf-8')
    datastore = (ROOT/'examples/companion_radio/DataStore.cpp').read_text(encoding='utf-8')
    handler = extract_braced(companion, 'bool MyMesh::handleCommand(')
    # Keep the complete preprocessing sequence through the shared primary
    # tuple validation. Only unrelated dispatch routes are omitted.
    dispatch = handler[:handler.index('  if (sender_timestamp == 0 && handleDirectCommand')]
    dispatch += extract_braced(handler, 'if (isCompanionRadioPrefsCommand(command))')
    dispatch += '\nreturn false;\n}'

    # Infrastructure now shares one float validator. Compile its definition
    # and the actual airtime call so the reboot checks exercise both.
    validator = infra.index('auto restoreFloat = []')
    airtime = infra.index('restoreFloat(_prefs->airtime_factor,', validator)
    infra_checks = infra[validator:infra.index(';', airtime) + 1]

    support = PREFERENCES_HARNESS[:PREFERENCES_HARNESS.index('int main(')]
    support = support.replace('@METHODS@', esp_recovery_helpers(datastore) + '\n'.join(extract_braced(datastore, sig) for sig in (
        'bool DataStore::loadPrefs(', 'bool DataStore::loadPrefsInt(', 'bool DataStore::savePrefs(')))
    replacements = {
        '@SAVE_PREFS@': extract_braced(header, 'bool savePrefs()'),
        '@COMMAND_FILTER@': extract_braced(companion, 'static bool isCompanionRadioPrefsCommand('),
        '@DISPATCH@': extract_braced(companion, 'void MyMesh::queueSavedRadioApply(') + '\n'
            + extract_braced(companion, 'const char* MyMesh::radioSettingReply(') + '\n'
            + extract_braced(companion, 'MyMesh::RadioSettingResult MyMesh::applyAndSaveRadioParams(') + '\n' + dispatch,
        '@COMPANION_SANITIZE@': re.search(r'if \(!isfinite\(_prefs\.airtime_factor\)\)[^;]+;', companion).group() + '\n'
            + re.search(r'_prefs\.airtime_factor = constrain\([^;]+;', companion).group() + '\n'
            + re.search(r'_prefs\.cr = constrain\([^;]+;',companion).group(),
        '@BINARY_SET_RADIO@': extract_braced(companion, 'if (cmd_frame[0] == CMD_SET_RADIO_PARAMS)'),
        '@INFRA_SANITIZE@': infra_checks,
        '@INFRA_SETTER@': extract_braced(infra, 'if (memcmp(config, "dutycycle ", 10) == 0)'),
        '@INFRA_RADIO@': extract_braced(infra, 'if (configKeyEquals(config, "radio"))').split('{', 1)[1].rsplit('}', 1)[0],
    }
    harness = support + HARNESS
    for marker, value in replacements.items():
        harness = harness.replace(marker, value)
    # Saving an unrelated field must not resurrect a failed tuple later.
    harness = harness.replace('static bool error(', '''static bool saveUnrelated(MyMesh& m) {
      m._prefs.ble_pin=654321;return m.savePrefs();
    }
    static bool error(''')
    return harness


def prepare_profile_metadata_boundary(work):
    """Supply only the SPIFFS syscall declaration, shared with the app test."""
    work = Path(work)
    (work / 'sys').mkdir(exist_ok=True)
    (work / 'sys/stat.h').write_text(STAT_HEADER, encoding='ascii')


class CompanionPrimaryRadioPersistenceTests(unittest.TestCase):
    def test_production_validation_rollback_and_dutycycle_boot(self):
        harness = production_primary_radio_harness()
        compiler = shutil.which('g++') or shutil.which('clang++')
        self.assertIsNotNone(compiler)
        with tempfile.TemporaryDirectory(prefix='companion-primary-radio-') as directory:
            work = Path(directory)
            prepare_profile_metadata_boundary(work)
            # Reuse the profile fixture's identity/crypto mocks and add only
            # unused JSON conversion links required by real NodePrefs adapters.
            utils = (ROOT/'test/mocks/Utils.h').read_text()
            utils = utils.replace('class Utils {\npublic:', '''class Utils {
public:
 static void printHex(Stream&,const uint8_t*,size_t){assert(false);}
 static void fromHex(uint8_t*,size_t,const char*){assert(false);}
''')
            (work/'Utils.h').write_text('#include <Arduino.h>\n#include <cassert>\n'+utils)
            (work/'Identity.h').write_text((ROOT/'test/mocks/Identity.h').read_text())
            transaction = (ROOT/'src/helpers/ContactFileTransaction.h').read_text()
            (work/'ContactFileTransaction.h').write_text(transaction.replace(
                '#include "IdentityStore.h"', '#include <helpers/IdentityStore.h>'))
            (work/'test.cpp').write_text(harness, encoding='utf-8')
            binary = work/('test.exe' if os.name=='nt' else 'test')
            flags = [] if os.name=='nt' else ['-fsanitize=address,undefined',
                '-fno-sanitize-recover=all','-fno-pie','-no-pie']
            build = subprocess.run([compiler,'-std=c++17','-Wall','-Wextra',
                '-Wno-unused-parameter','-Wno-sign-compare','-Wno-reorder',
                '-DESP32_PLATFORM=1',*flags,'-I',str(work),
                '-I',str(ROOT/'test/fixtures'),
                '-I',str(ROOT/'test/fixtures/radio_profiles/mocks'),
                '-I',str(ROOT/'test/mocks'),'-I',str(ROOT/'src'),
                '-I',str(ROOT/'src/helpers'),'-I',str(ROOT),str(work/'test.cpp'),
                *[str(ROOT/'src/helpers'/name) for name in (
                    'ConfigSerializer.cpp','DynamicConfigSerializer.cpp',
                    'CommonRadioPrefs.cpp','radiolib/RXPowerSaving.cpp',
                    'radiolib/RXPowerSavingCLI.cpp','TxtDataHelpers.cpp','RadioProfileCLI.cpp')],
                '-o',str(binary)],capture_output=True,text=True)
            self.assertEqual(build.returncode,0,build.stdout+build.stderr)
            run = subprocess.run([str(binary)],capture_output=True,text=True)
            self.assertEqual(run.returncode,0,run.stdout+run.stderr)


if __name__=='__main__':
    unittest.main()
