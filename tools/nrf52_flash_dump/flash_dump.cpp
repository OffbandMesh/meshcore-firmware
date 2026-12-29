// Read-only flash dump image for nRF52840 boards (#2734).
//
// Flashed app-only through the bootloader, it lets a host read back the whole
// internal flash (MBR, SoftDevice, bootloader, and the settings/identity
// filesystems the UF2 bootloader's CURRENT.UF2 leaves out), FICR, UICR and the
// external QSPI flash chip, over USB serial. scripts/nrf52_flash_dump.py drives it.
//
// It NEVER WRITES. No NVMC access, no filesystem mount (InternalFS.begin()
// formats on a failed mount, so it is not used), no erase or program command
// to the QSPI chip. The only commands it sends the chip are JEDEC ID (0x9F),
// release from deep power-down (0xAB), and reads. The radio stays unpowered:
// initVariant() holds LORA_PWR_EN LOW.
//
// Protocol, one request per line:
//   I                      -> "ID deviceid=<16 hex> jedec=<6 hex> flash=<n> qspi=<n> proto=1"
//   R <F|Q> <addr hex> <len dec>
//                          -> "D <addr hex> <len> <crc32 hex>\n" + <len> raw bytes
//   anything else          -> "E <reason>"
// F reads memory-mapped space (internal flash, FICR, UICR only). Q reads the
// QSPI chip. len is 4..4096 and a multiple of 4.

#include <Arduino.h>
#include <Adafruit_TinyUSB.h>   // USB CDC Serial; named so the library finder links it
#include <nrfx_qspi.h>

// Some variant.h files name QSPI pins on a board that has no flash chip there. On
// the GAT562 30S those pins are the joystick, and probing would drive them (#2829).
// Such an env sets FLASHDUMP_NO_QSPI, and the ID line then reports qinit=1.
#if defined(FLASHDUMP_NO_QSPI)
  #undef PIN_QSPI_SCK
#endif

namespace {

constexpr uint32_t kProtoVersion = 1;
constexpr uint32_t kMaxChunk = 4096;
constexpr uint32_t kInternalFlashSize = 0x100000;  // nRF52840: 1 MB
constexpr uint32_t kFicrBase = 0x10000000, kFicrSize = 0x400;
constexpr uint32_t kUicrBase = 0x10001000, kUicrSize = 0x400;

uint32_t g_qspi_size = 0;  // 0 = no chip found
uint32_t g_jedec = 0;
alignas(4) uint8_t g_buf[kMaxChunk];

uint32_t crc32(const uint8_t* p, uint32_t n) {
  uint32_t c = 0xFFFFFFFFu;
  while (n--) {
    c ^= *p++;
    for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
  }
  return ~c;
}

bool memRangeOk(uint32_t a, uint32_t n) {
  uint32_t end = a + n;
  if (end < a) return false;
  if (end <= kInternalFlashSize) return true;
  if (a >= kFicrBase && end <= kFicrBase + kFicrSize) return true;
  if (a >= kUicrBase && end <= kUicrBase + kUicrSize) return true;
  return false;
}

bool qspiCinstr(uint8_t opcode, uint8_t len, uint8_t* rx) {
  nrf_qspi_cinstr_conf_t c = NRFX_QSPI_DEFAULT_CINSTR(opcode, (nrf_qspi_cinstr_len_t)len);
  c.io2_level = true;   // WP# high
  c.io3_level = true;   // HOLD# high: low would hold the chip and garble the command
  c.wren = false;       // never set the write-enable latch
  return nrfx_qspi_cinstr_xfer(&c, NULL, rx) == NRFX_SUCCESS;
}

// Why the last QSPI detection failed, reported on the ID line as qinit=<n>, so a
// "no QSPI chip" result says which step failed instead of only that it did (#2768):
// 0 found, 1 no QSPI pins on this board, 2 nrfx_qspi_init failed,
// 3 JEDEC command failed, 4 JEDEC answered but the ID isn't a flash chip.
uint32_t g_qinit = 1;
bool g_qspi_up = false;

void qspiDetect();

// Some boards power the chip through a switch (the MeshTracker X1's PIN_FLASH_EN,
// P0.15), driven high in initVariant() only milliseconds before setup(). Probing
// that soon reads an unpowered chip as JEDEC 000000, which is what the first X1
// dump saw (#2768). So wait for the rail, and try detection a few times.
void qspiInit() {
#if defined(PIN_QSPI_SCK)
  delay(50);
  for (int attempt = 0; attempt < 5 && g_qspi_size == 0; attempt++) {
    if (attempt) delay(100);
    qspiDetect();
  }
#endif
}

void qspiDetect() {
#if defined(PIN_QSPI_SCK)
  if (g_qspi_up) { nrfx_qspi_uninit(); g_qspi_up = false; }
  // Filled in by hand: the core's nrfx_config.h has no default IRQ priority for
  // the NRFX_QSPI_DEFAULT_CONFIG macro.
  nrfx_qspi_config_t cfg = {};
  cfg.xip_offset = 0;
  cfg.pins.sck_pin = g_ADigitalPinMap[PIN_QSPI_SCK];
  cfg.pins.csn_pin = g_ADigitalPinMap[PIN_QSPI_CS];
  cfg.pins.io0_pin = g_ADigitalPinMap[PIN_QSPI_IO0];
  cfg.pins.io1_pin = g_ADigitalPinMap[PIN_QSPI_IO1];
  cfg.pins.io2_pin = g_ADigitalPinMap[PIN_QSPI_IO2];
  cfg.pins.io3_pin = g_ADigitalPinMap[PIN_QSPI_IO3];
  cfg.prot_if.readoc = NRF_QSPI_READOC_FASTREAD;  // single-line 0x0B: no QE bit needed
  cfg.prot_if.writeoc = NRF_QSPI_WRITEOC_PP;      // required field; never used
  cfg.prot_if.addrmode = NRF_QSPI_ADDRMODE_24BIT;
  cfg.prot_if.dpmconfig = false;
  cfg.phy_if.sck_delay = 0x05;
  cfg.phy_if.dpmen = false;
  cfg.phy_if.spi_mode = NRF_QSPI_MODE_0;
  cfg.phy_if.sck_freq = NRF_QSPI_FREQ_DIV16;      // 2 MHz: slow and safe
  cfg.irq_priority = 6;
  if (nrfx_qspi_init(&cfg, NULL, NULL) != NRFX_SUCCESS) { g_qinit = 2; return; }
  g_qspi_up = true;

  uint8_t dummy[4] = {0};
  qspiCinstr(0xAB, NRF_QSPI_CINSTR_LEN_1B, dummy);  // release from deep power-down
  delayMicroseconds(50);

  uint8_t id[4] = {0};
  if (!qspiCinstr(0x9F, NRF_QSPI_CINSTR_LEN_4B, id)) { g_qinit = 3; return; }
  g_jedec = ((uint32_t)id[0] << 16) | ((uint32_t)id[1] << 8) | id[2];
  uint8_t cap = id[2];  // JEDEC capacity code: size = 2^code bytes
  if (id[0] != 0x00 && id[0] != 0xFF && cap >= 0x10 && cap <= 0x19) {
    g_qspi_size = 1u << cap;
    g_qinit = 0;
  } else {
    g_qinit = 4;
  }
#endif
}

void reply(const char* s) { Serial.println(s); }

void handleId() {
  // A chip not found at boot gets another try each time the host asks, so a slow
  // rail costs a re-run of the reader, not a reflash.
  if (g_qspi_size == 0) qspiInit();
  char line[140];
  snprintf(line, sizeof line, "ID deviceid=%08lX%08lX jedec=%06lX flash=%lu qspi=%lu proto=%lu qinit=%lu",
           (unsigned long)NRF_FICR->DEVICEID[1], (unsigned long)NRF_FICR->DEVICEID[0],
           (unsigned long)g_jedec, (unsigned long)kInternalFlashSize,
           (unsigned long)g_qspi_size, (unsigned long)kProtoVersion, (unsigned long)g_qinit);
  reply(line);
}

void handleRead(char region, uint32_t addr, uint32_t len) {
  if (len < 4 || len > kMaxChunk || (len & 3) || (addr & 3)) { reply("E bad length or alignment"); return; }
  if (region == 'F') {
    if (!memRangeOk(addr, len)) { reply("E address outside flash/FICR/UICR"); return; }
    memcpy(g_buf, (const void*)(uintptr_t)addr, len);
  } else if (region == 'Q') {
    if (g_qspi_size == 0) { reply("E no QSPI chip"); return; }
    if (addr + len > g_qspi_size || addr + len < addr) { reply("E address outside QSPI chip"); return; }
    if (nrfx_qspi_read(g_buf, len, addr) != NRFX_SUCCESS) { reply("E QSPI read failed"); return; }
  } else {
    reply("E unknown region"); return;
  }
  char hdr[64];
  snprintf(hdr, sizeof hdr, "D %08lX %lu %08lX", (unsigned long)addr, (unsigned long)len,
           (unsigned long)crc32(g_buf, len));
  reply(hdr);
  Serial.write(g_buf, len);
  Serial.flush();
}

char g_line[64];
size_t g_len = 0;

void handleLine(char* s) {
  if (s[0] == 'I' && s[1] == 0) { handleId(); return; }
  if (s[0] == 'R' && s[1] == ' ') {
    char region = s[2];
    char* p = s + 3;
    uint32_t addr = strtoul(p, &p, 16);
    uint32_t len = strtoul(p, &p, 10);
    handleRead(region, addr, len);
    return;
  }
  reply("E unknown command");
}

}  // namespace

void setup() {
  Serial.begin(115200);
  qspiInit();
  pinMode(LED_BUILTIN, OUTPUT);
}

void loop() {
  // Slow blink: the dump image is running and the radio is off.
  digitalWrite(LED_BUILTIN, (millis() / 1000) & 1);
  while (Serial.available()) {
    int c = Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      g_line[g_len] = 0;
      if (g_len) handleLine(g_line);
      g_len = 0;
    } else if (g_len < sizeof(g_line) - 1) {
      g_line[g_len++] = (char)c;
    }
  }
}
