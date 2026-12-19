#include "fake.h"
SoftwareWire SoftWire;
#include "MeshSolarBms.cpp"
#include "server.h"

int main() {
  using namespace mesh::power;
  char temperature[10];
  assert(std::string(solar::tempText(temperature, INT16_MIN)) == "-3276.8");
  assert(std::string(solar::tempText(temperature, -1)) == "-0.1");
  assert(std::string(solar::tempText(temperature, 0)) == "0.0");
  assert(std::string(solar::tempText(temperature, INT16_MAX)) == "3276.7");
  auto &g = SoftWire;
  assert(cmd("get bms").find("ERR") == 0);
  beginSolarBms();
  g.regs[8] = 2731;
  g.regs[9] = 11100;
  g.regs[10] = uint16_t(-225);
  g.regs[11] = uint16_t(-105);
  g.regs[13] = 73;
  g.regs[15] = 2100;
  g.regs[16] = 2750;
  g.regs[20] = 1500;
  g.regs[21] = 12600;
  g.put(32 * 0x54, 0x206);
  g.put(32 * 0x51 + 2, 0x0800);
  g.put(32 * 0x71, 3700);
  g.put(32 * 0x71 + 2, 3701);
  g.put(32 * 0x71 + 4, 3699);
  g.put(32 * 0x71 + 8, 11102);
  g.put(32 * 0x71 + 10, 11103);
  g.put(32 * 0x72 + 2, 2720);
  g.put(32 * 0x72 + 10, 2731);
  g.put(0x447d, 0x303f);
  g.put(0x447f, 0x0c01);
  g.put(0x4481, 2500);
  g.put(0x4484, 3000);
  g.put(0x4488, 4300);
  g.put(0x4491, 3900);
  g.put(0x4497, 6000);
  g.put(0x449a, 8000);
  g.put(0x44a0, -6000);
  g.put(0x44a3, -8000);
  g.put(0x44b5, 550);
  g.put(0x44b8, 500);
  g.put(0x44ba, 600);
  g.put(0x44bd, 550);
  g.put(0x44c4, 0);
  g.put(0x44c7, 50);
  g.put(0x44c9, -50);
  g.memory[0x44cb] = 2;
  g.put(0x44cc, 50);
  g.memory[0x4579] = 6;
  g.memory[0x457a] = 4;
  g.memory[0x457b] = 2;
  g.memory[0x4085] = 6;
  memcpy(g.memory + 0x4086, "BQ4050", 6);
  g.memory[0x409a] = 4;
  memcpy(g.memory + 0x409b, "LION", 4);
  assert(cmd("get bms") == "> BQ4050 11100mV -225mA 73% temp=-0.1C");
  assert(cmd("get bms.amps").find("-225mA average=-105mA") != std::string::npos);
  assert(cmd("get bms.voltage").find("BAT=11102 PACK=11103 cells=3700,3701,3699,n/a") != std::string::npos);
  assert(cmd("get bms.temp").find("cell=-0.1 FET=n/a TS1=-1.2 TS2=n/a") != std::string::npos);
  assert(cmd("get bms.status").find("08000000 utd") != std::string::npos);
  assert(cmd("get bms.capacity").find("mAh") != std::string::npos);
  g.regs[3] = 0x8000;
  assert(cmd("get bms.capacity").find("10mWh") != std::string::npos);
  assert(cmd("get bms.charge").find("1500mA 12600mV") != std::string::npos);
  assert(cmd("get bms.limits.voltage").find("cuv=2500") != std::string::npos);
  assert(cmd("get bms.limits.temp").find("utd=-5.0") != std::string::npos);
  assert(cmd("get bms.limits").find("discharge=-5.0..60.0C") != std::string::npos);
  assert(cmd("get bms.limits.current").find("ocd1=-6000") != std::string::npos);
  assert(cmd("get bms.limit utd") == "> utd on trip=-5.0C recovery=5.0C delay=2s");
  assert(cmd("get bms.profile").find("3S") != std::string::npos);
  assert(cmd("get bms.limits.charge").find("gauge") != std::string::npos);
  for (size_t i = 1; i < 16; ++i)
    cmd("get bms.status", false, i);
  CayenneLPP lpp;
  addSolarBmsTelemetry(lpp);
  assert(lpp.soc == 73 && lpp.charge == 0 && lpp.discharge == 0.225f && lpp.temp == -0.1f);
  assert(solarBatteryMv() == 11102);
  const char *change = "set bms.limit utd -10 confirm";
  Server server{};
  ClientInfo admin{PERM_ACL_ADMIN}, guest{PERM_ACL_GUEST};
  const auto remote = bmsAccess(1234, &admin);
  assert(remote == BmsAccess::RemoteAdmin && bmsAccess(0, &admin) == remote);
  assert(bmsAccess(0, &guest) == BmsAccess::RemoteReadOnly);
  assert(bmsAccess(1234, static_cast<ClientInfo *>(nullptr)) == BmsAccess::RemoteReadOnly);
  g.regs[8] = 2942;
  assert(cmd(change).find("admin login") != std::string::npos);
  assert(cmd(change, remote).find("no active faults") != std::string::npos);
  assert(cmd(change, true).find("ERR") == 0); // Active fault
  g.put(32 * 0x51 + 2, 0);
  g.put(32 * 0x54, 0x306);
  assert(cmd(change, remote).find("sealed") != std::string::npos);
  assert(cmd(change, true).find("sealed") != std::string::npos);
  assert(cmd("get bms.limits").find("sealed") != std::string::npos);
  assert(cmd("get bms.current").find("-225mA") != std::string::npos);
  g.put(32 * 0x54, 0x206);
  assert(cmd(change, true).find("ERR check cell thermistor") == 0);
  g.put(32 * 0x72 + 2, 2942);
  g.put(32 * 0x72 + 10, 2942);
  g.put(0x44c4, -10);
  assert(cmd(change, true).find("ERR check charge protection") == 0);
  g.put(0x44c4, 0);
  g.memory[0x4085] = 0;
  assert(cmd(change, true).find("ERR require BQ4050") == 0);
  g.memory[0x4085] = 6;
  g.memory[0x4480] = 0x08;
  assert(cmd(change, true).find("ERR require protected") == 0);
  g.memory[0x4480] = 0x0c;
  for (bool *fault : { &g.nack, &g.badPec, &g.wrongEcho, &g.wrongLength, &g.drop, &locked }) {
    *fault = true;
    now += 1001;
    assert(solarBatteryMv() == 0);
    assert(cmd("get bms.temp").find("ERR") == 0);
    assert(cmd(change, true).find("ERR") == 0);
    *fault = false;
  }
  for (const char *c :
       { "set bms.limit utd -21 confirm", "set bms.limit utd 5 confirm", "set bms.limit utc -5 confirm",
         "set bms.limit occ1 8001 confirm", "set bms.limit ocd2 -50 confirm",
         "set bms.limit cov 4400 confirm", "set bms.limit cuv 2000 confirm", "set bms.limit 0x44c9 0 confirm",
         "set bms.limit utd -10", "set bms.limit utd -9x confirm", "set bms.limit utd 99999999999999 confirm",
         "set bms.limit utd -1 confirm yes" })
    assert(cmd(c, true).find("ERR") == 0);
  assert(g.writes == 0);
  assert(cmd(change, bmsAccess(0, &guest)).find("admin login") != std::string::npos);
  assert(cmd(change, bmsAccess(99, &guest)).find("admin login") != std::string::npos);
  assert(cmd(change, bmsAccess(99)).find("admin login") != std::string::npos);
  assert(cmd("set bms.limit utd -10", remote).find("ERR") == 0);
  assert(cmd("set bms.limit utc -1 confirm", remote).find("ERR") == 0);
  for (bool room : {false, true}) {
    for (int role : {PERM_ACL_GUEST, PERM_ACL_READ_ONLY, PERM_ACL_READ_WRITE,
                     PERM_ACL_FILTER_MGR, PERM_ACL_REGION_MGR}) {
      server.acl.client.permissions = role;
      assert(server.run(room, change).find("admin login") != std::string::npos);
    }
    server.acl.client = admin;
    for (int index : {-1, 1})
      assert(server.run(room, change, index).find("admin login") != std::string::npos);
    assert(server.run(room, "get bms.support").find("set bms.limit") != std::string::npos);
  }
  assert(g.writes == 0);
  assert(server.run(false, change) == "OK utd verified");
  assert(cmd(change, remote) == "OK unchanged");
  assert(cmd(change, true) == "OK unchanged");
  assert(g.writes == 1 && solar::value(g.memory, 0x44c9) == -100);
  assert(solar::value(g.memory, 0x44c4) == 0 && g.memory[0x44cb] == 2);
  assert(cmd("set bms.limit cuv 2800 confirm", true) == "OK cuv verified");
  assert(cmd("set bms.limit ocd1 -5200 confirm", true) == "OK ocd1 verified");
  g.ignoreWrite = true;
  assert(cmd("set bms.limit otc 53 confirm", remote).find("ERR write unverified") == 0);
  assert(g.writes == 4);
  g.ignoreWrite = false;
  g.put(32 * 0x72 + 12, 2952);
  g.put(0x44bf, 800);
  g.put(0x44c2, 650);
  for (int offset : { 0, 4, 6 }) {
    g.put(0x4486 + offset, 4300);
    g.put(0x448f + offset, 3900);
  }
  // Compare the entire simulated DF, including the enable bits, recovery
  // points, adjacent COV bands and shared overcurrent tier delays.
  struct Case {
    const char *setting;
    unsigned address;
    int raw;
  };
  const Case updates[] = {
    { "utc 2", 0x44c4, 20 },       { "otc 53", 0x44b5, 530 },     { "otd 58", 0x44ba, 580 },
    { "otf 75", 0x44bf, 750 },     { "cov 4250", 0x4488, 4250 },  { "cov.low 4230", 0x4486, 4230 },
    { "cov.high 4240", 0x448a, 4240 }, { "cov.rec 4220", 0x448c, 4220 },
    { "occ1 5500", 0x4497, 5500 }, { "occ2 7000", 0x449a, 7000 }, { "ocd2 -7500", 0x44a3, -7500 }
  };
  for (auto &test : updates) {
    std::vector<uint8_t> expected(g.memory + 0x4000, g.memory + 0x6000);
    expected[test.address - 0x4000] = uint8_t(test.raw);
    expected[test.address - 0x4000 + 1] = uint8_t(uint16_t(test.raw) >> 8);
    const auto change = std::string("set bms.limit ") + test.setting + " confirm";
    assert(cmd(change.c_str(), true).find("OK ") == 0);
    assert(!memcmp(g.memory + 0x4000, expected.data(), expected.size()));
  }

  // MeshTower V1 LiIonDump1.gg.csv, mikerocklewitz/meshsolarv1bms 7e6f24d.
  // These configuration fields are also present in dumps 2 and 3. The
  // live readings and gauge access level are simulated independently.
  g.put(32 * 0x54, 0x106);
  memcpy(g.memory + 0x4086, "bq4050", 6);
  g.memory[0x4579] = 0x1f;
  g.memory[0x457a] = 0x01;
  g.memory[0x457b] = 0x37;
  g.put(0x447d, 0x35ff);
  g.put(0x447f, 0x0395);
  g.put(0x4481, 2500);
  g.put(0x4484, 2650);
  g.put(0x44c4, 0);
  g.put(0x44c9, 0);
  g.memory[0x44cb] = 20;
  for (int i = 1; i <= 4; ++i) g.put(32 * 0x72 + 2 * i, 2942);
  const int before = g.writes;
  assert(cmd("get bms.profile", remote).find("4S") != std::string::npos);
  assert(cmd("get bms.status", remote).find("full") != std::string::npos);
  assert(cmd("get bms.limit utd", remote) == "> utd off trip=0.0C recovery=5.0C delay=20s");
  assert(cmd(change, remote).find("utd protection is off") != std::string::npos);
  assert(cmd("set bms.limit utc 1 confirm", remote).find("utc protection is off") != std::string::npos);
  const char *raiseCutoff = "set bms.limit cuv 2600 confirm";
  assert(cmd(raiseCutoff, remote).find("ERR check live cell") == 0);
  g.put(32 * 0x71 + 6, 2599);
  assert(cmd(raiseCutoff, remote).find("ERR check live cell") == 0);
  g.put(32 * 0x71 + 6, 3700);
  assert(cmd("set bms.limit cuv 2400 confirm", remote).find("ERR") == 0);
  assert(g.writes == before);
  assert(server.run(true, raiseCutoff) == "OK cuv verified");
  assert(g.memory[0x4480] == 3 && g.writes == before + 1);
  // A configured 4S pack with active cold trips may update UTD only when
  // UTC is also enabled and every configured sensor reports a safe reading.
  g.memory[0x4480] = 0x0b;
  assert(cmd(change, remote).find("ERR require protected") == 0);
  g.memory[0x4480] = 0x0f;
  g.put(32 * 0x72 + 8, 2720);
  assert(cmd(change, remote).find("ERR check cell thermistor TS4") == 0);
  g.put(32 * 0x72 + 8, 2942);
  assert(cmd(change, remote) == "OK utd verified");
  assert(g.writes == before + 2 && g.memory[0x4480] == 0x0f);
  server.acl.client = guest;
  assert(server.run(true, change).find("admin login") != std::string::npos);
  assert(g.writes == before + 2);
}
