#define FLAME_PIN   1  //PB1
#define AMBIENT_PIN 4 // PB4 optional LED

// ── Fast LFSR random ─────────────────────────────────────────────────────────
static uint16_t lfsr = 0xBEEF;
static inline uint8_t rnd8() {
  uint8_t lsb = lfsr & 1;
  lfsr >>= 1;
  if (lsb) lfsr ^= 0xB400;
  return (uint8_t)(lfsr & 0xFF);
}

// ── Smooth approach ──────────────────────────────────────────────────────────
static int16_t toward(int16_t cur, int16_t tgt, uint8_t spd) {
  if (cur < tgt) { cur += spd; if (cur > tgt) cur = tgt; }
  else if (cur > tgt) { cur -= spd; if (cur < tgt) cur = tgt; }
  return cur;
}

// ── Triangle wave (cheap Perlin substitute) ──────────────────────────────────
static int8_t triWave(uint8_t p) {
  return (p < 128) ? (int8_t)(p / 2 - 32) : (int8_t)(96 - p / 2);
}

// ── Oscillator state ─────────────────────────────────────────────────────────
struct Osc { uint8_t phase; uint8_t speed; uint8_t amp; };
static Osc osc[3] = {
  {0,   3,  40},   // slow base breath    — amp increased
  {64,  9,  28},   // medium flicker      — amp increased
  {128, 27, 14},   // fast turbulence     — amp increased
};

// ── Base wander ──────────────────────────────────────────────────────────────
static int16_t baseTarget  = 165;
static int16_t baseCurrent = 165;
static uint8_t baseTimer   = 0;

// ── Gust FSM ─────────────────────────────────────────────────────────────────
enum GustState : uint8_t { IDLE, RAMP_DOWN, HOLD, RAMP_UP, SHIMMER };
static GustState gustState = IDLE;
static uint8_t   gustTimer = 0;
static int16_t   gustDip   = 0;
static int16_t   gustDipTgt = 0;
static uint8_t   shimmerAmp = 0;

// ── Extinction ───────────────────────────────────────────────────────────────
static bool    extinction = false;
static uint8_t extTimer   = 0;
static int16_t extLevel   = 0;

// ── Deep-dip micro-events ────────────────────────────────────────────────────
// Sudden 40–70 pt drop lasting ~6–10 frames, fast recovery
static int16_t deepDip      = 0;
static int16_t deepDipTgt   = 0;
static uint8_t deepDipTimer = 0;

// ── Startup sputter ──────────────────────────────────────────────────────────
static uint8_t startupFrames = 70;

// ── Ambient LED ──────────────────────────────────────────────────────────────
static uint8_t ambPhase    = 0;
static uint8_t ambPWMCount = 0;

static void ambientWrite(uint8_t val) {
  ambPWMCount++;
  if (val > ambPWMCount) PORTB |=  (1 << AMBIENT_PIN);
  else                   PORTB &= ~(1 << AMBIENT_PIN);
}

// ── Brightness computation ───────────────────────────────────────────────────
static uint8_t computeBrightness() {

  // 1. Perlin-style harmonic noise
  int16_t noise = 0;
  for (uint8_t i = 0; i < 3; i++) {
    osc[i].phase += osc[i].speed;
    noise += (int16_t)triWave(osc[i].phase) * (int16_t)osc[i].amp / 32;
  }
  // noise ≈ -45..+45

  // 2. Base wander: 140–190 (dimmer range)
  baseTimer++;
  if (baseTimer > 20) {
    baseTimer  = 0;
    baseTarget = 140 + (rnd8() % 50);
  }
  baseCurrent = toward(baseCurrent, baseTarget, 1);

  // 3. Gust FSM
  if (gustState == IDLE) {
    gustDip = toward(gustDip, 0, 3);
    if (rnd8() < 3) {
      // Deeper gust: -60 to -140
      gustDipTgt = -(int16_t)(60 + rnd8() % 80);
      gustTimer  = 18 + rnd8() % 40;
      gustState  = RAMP_DOWN;
      if (rnd8() < 14) {                          // ~5.5% extinction chance
        extinction  = true;
        extTimer    = 70 + rnd8() % 70;
        extLevel    = 0;
        gustDipTgt  = -(int16_t)(baseCurrent - 10); // drop to ~10
      }
    }
  } else if (gustState == RAMP_DOWN) {
    gustDip = toward(gustDip, gustDipTgt, 6);    // faster ramp down
    if (gustDip <= gustDipTgt + 2 || --gustTimer == 0) {
      gustTimer = 8 + rnd8() % 18;
      gustState = HOLD;
    }
  } else if (gustState == HOLD) {
    if (--gustTimer == 0) {
      gustTimer  = 25 + rnd8() % 45;
      gustState  = RAMP_UP;
      shimmerAmp = extinction ? 80 : 30;
    }
  } else if (gustState == RAMP_UP) {
    gustDip = toward(gustDip, 0, 4);
    if (gustDip >= -2 || --gustTimer == 0) {
      gustState  = SHIMMER;
      gustTimer  = 30;
      extinction = false;
    }
  } else {   // SHIMMER
    if (shimmerAmp > 0) shimmerAmp -= 2;
    if (--gustTimer == 0) { gustState = IDLE; shimmerAmp = 0; }
  }

  // 4. Extinction extra dip
  if (extinction && extTimer > 0) {
    extTimer--;
    extLevel = toward(extLevel, -(baseCurrent - 8), 5);
  } else {
    extLevel = toward(extLevel, 0, 2);
  }

  // 5. Post-gust shimmer
  int16_t shimmer = 0;
  if (shimmerAmp > 0) {
    shimmer = (int16_t)(rnd8() % shimmerAmp) - shimmerAmp / 2;
  }

  // 6. Deep-dip micro-events (new in v3)
  // Independent of gusts — random 40–70 pt dips, ~6–10 frame duration
  if (deepDipTimer == 0) {
    deepDip = toward(deepDip, 0, 8);             // fast recovery
    if (rnd8() < 6) {                            // ~2.3% chance per frame
      deepDipTgt   = -(int16_t)(40 + rnd8() % 30);
      deepDipTimer = 6 + rnd8() % 8;
    }
  } else {
    deepDipTimer--;
    deepDip = toward(deepDip, deepDipTgt, 20);   // instant drop
    if (deepDipTimer == 0) deepDipTgt = 0;
  }

  // 7. Startup sputter
  int16_t startup = 0;
  if (startupFrames > 0) {
    startupFrames--;
    uint8_t r = rnd8();
    startup = (startupFrames > 30) ? (int16_t)(r % 160) - 80
                                   : (int16_t)(r % 50)  - 25;
  }

  // 8. Ambient LED independent breath (50–95)
  ambPhase += 1;
  uint8_t amb = 72 + (uint8_t)((int8_t)triWave(ambPhase) * 22 / 32);
  ambientWrite(amb);

  // 9. Sum all layers
  int16_t b = baseCurrent + noise + gustDip + extLevel
            + shimmer + deepDip + startup;
  if (b < 6)   b = 6;
  if (b > 255) b = 255;
  return (uint8_t)b;
}

// ── Arduino ──────────────────────────────────────────────────────────────────
void setup() {
  pinMode(FLAME_PIN,   OUTPUT);
  pinMode(AMBIENT_PIN, OUTPUT);
  analogWrite(FLAME_PIN, 0);
}

void loop() {
  analogWrite(FLAME_PIN, computeBrightness());
  delay(8);   // 125 Hz @ 8 MHz internal clock
}
