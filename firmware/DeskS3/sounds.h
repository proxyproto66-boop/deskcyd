// The sound library shared by every screen: little synthesized sounds, nothing stored
// (names and order in ui.h), and the task that plays them. Included inside namespace sound,
// after the board has declared txh (its I2S output channel) and task.
#ifndef SND_GAIN
#define SND_GAIN 1.0f
#endif
#ifndef SND_AMP_ON             // boards that can switch their speaker amp off between sounds
#define SND_AMP_ON()
#define SND_AMP_OFF()
#endif
// ---- the sound library: little synthesized sounds, nothing stored (names and order in ui.h) ----
enum { WV_SIN, WV_SQR, WV_SAW, WV_TRI, WV_NOISE };
// one note: starts at ms, pitch slides f0 -> f1 Hz over dur ms, fades away at `decay` per second
struct SndNote { uint16_t at, f0, f1, dur; uint8_t wave; uint16_t decay; uint8_t amp; };
struct SndDef { uint8_t n; SndNote note[4]; };
static const SndDef SNDS[] = {
  {2, {{0, 2600, 2600, 30, WV_SIN, 260, 70}, {0, 1300, 1300, 30, WV_SIN, 260, 30}}},            // Tick
  {1, {{0, 4000, 4000, 14, WV_NOISE, 420, 80}}},                                                 // Click
  {1, {{0, 900, 260, 50, WV_SIN, 60, 100}}},                                                     // Pop
  {1, {{0, 380, 1300, 75, WV_SIN, 36, 90}}},                                                     // Bubble
  {3, {{0, 1568, 1568, 480, WV_SIN, 8, 55}, {0, 2349, 2349, 380, WV_SIN, 11, 30},
       {0, 3136, 3136, 260, WV_SIN, 17, 15}}},                                                   // Chime
  {1, {{0, 1046, 1046, 55, WV_SQR, 18, 45}}},                                                    // Retro bleep
  {2, {{0, 3000, 3000, 12, WV_NOISE, 560, 60}, {0, 190, 140, 28, WV_SIN, 110, 45}}},             // Typewriter
  {2, {{0, 1600, 700, 42, WV_SIN, 46, 80}, {42, 900, 1500, 32, WV_SIN, 80, 50}}},                // Water drop
  {2, {{0, 820, 820, 70, WV_SIN, 64, 80}, {0, 1650, 1650, 45, WV_SIN, 100, 35}}},                // Wood block
  {4, {{0, 230, 120, 75, WV_SQR, 36, 45}, {0, 500, 500, 45, WV_NOISE, 70, 30},
       {150, 230, 120, 75, WV_SQR, 36, 45}, {150, 500, 500, 45, WV_NOISE, 70, 30}}},             // Shark chomp
  {3, {{0, 2093, 2093, 100, WV_SIN, 28, 38}, {65, 2637, 2637, 100, WV_SIN, 28, 38},
       {130, 3136, 3136, 180, WV_SIN, 18, 38}}},                                                 // Sparkle
  {2, {{0, 880, 880, 75, WV_SAW, 28, 40}, {0, 1320, 1320, 75, WV_SAW, 28, 22}}},                 // Synth blip
  {3, {{0, 220, 220, 420, WV_SAW, 6, 32}, {0, 277, 277, 420, WV_SAW, 6, 28},
       {0, 330, 330, 420, WV_SAW, 6, 28}}},                                                      // Synth stab
  {1, {{0, 2200, 2200, 40, WV_NOISE, 80, 40}}},                                                  // Pencil
  {3, {{0, 523, 523, 190, WV_TRI, 9, 50}, {130, 659, 659, 190, WV_TRI, 9, 50},
       {260, 784, 784, 340, WV_TRI, 7, 50}}},                                                    // Ta-da
  {4, {{0, 880, 880, 160, WV_SQR, 4, 38}, {190, 660, 660, 160, WV_SQR, 4, 38},
       {380, 880, 880, 160, WV_SQR, 4, 38}, {570, 660, 660, 160, WV_SQR, 4, 38}}},               // Two-tone
  {4, {{0, 392, 392, 620, WV_TRI, 4, 28}, {110, 523, 523, 520, WV_TRI, 4, 28},
       {220, 659, 659, 460, WV_TRI, 4, 28}, {330, 784, 784, 420, WV_TRI, 4, 28}}},               // Rise
  {4, {{0, 523, 523, 85, WV_SQR, 5, 32}, {95, 659, 659, 85, WV_SQR, 5, 32},
       {190, 784, 784, 85, WV_SQR, 5, 32}, {285, 1046, 1046, 220, WV_SQR, 5, 32}}},              // 8-bit boot
  {2, {{0, 1200, 600, 260, WV_SQR, 2, 34}, {320, 1200, 600, 260, WV_SQR, 2, 34}}},               // Siren
  {2, {{0, 880, 880, 540, WV_SIN, 6, 50}, {0, 1320, 1320, 420, WV_SIN, 8, 25}}},                 // Soft chime
  {2, {{0, 220, 880, 520, WV_SAW, 3, 30}, {0, 330, 1320, 520, WV_SAW, 3, 20}}},                  // Synth rise
  {4, {{0, 784, 784, 90, WV_SQR, 4, 32}, {100, 1046, 1046, 90, WV_SQR, 4, 32},
       {200, 1318, 1318, 90, WV_SQR, 4, 32}, {300, 1568, 1568, 260, WV_SQR, 4, 32}}},            // 8-bit win
};
static_assert(sizeof(SNDS) / sizeof(SNDS[0]) == SND_COUNT, "sound list and names (ui.h) must match");

static void soundTask(void *) {
  const int RATE = 16000, CH = 240;          // 15 ms at a time
  static int16_t buf[CH * 2];
  uint32_t req = 0;
  for (;;) {
    if (!req) {
      // let the last sound finish playing out, then switch the amp off until the next one
      if (xTaskNotifyWait(0, 0xFFFFFFFF, &req, pdMS_TO_TICKS(250)) != pdTRUE || !req) {
        SND_AMP_OFF();
        req = 0;
        xTaskNotifyWait(0, 0xFFFFFFFF, &req, portMAX_DELAY);
      }
    }
    int id = (int)(req >> 8) - 1, vol = req & 0xFF;
    req = 0;
    if (vol <= 0 || id < 0 || id >= SND_COUNT) continue;
    SND_AMP_ON();
    const SndDef &d = SNDS[id];
    // the old loudest tick is the middle of the slider; the top is as loud as the speaker goes cleanly
    float amp = 9000.0f * powf(vol / 50.0f, 1.86f);
    if (amp > 32000.0f) amp = 32000.0f;
    int total = 0;
    for (int j = 0; j < d.n; j++) total = max(total, (d.note[j].at + d.note[j].dur) * RATE / 1000);
    float ph[4] = {0, 0, 0, 0}, hold[4] = {0, 0, 0, 0};
    uint32_t seed = 0x9E3779B9u;
    for (int s0 = 0; s0 < total; s0 += CH) {
      for (int i = 0; i < CH; i++) {
        int smp = s0 + i;
        float sum = 0;
        for (int j = 0; j < d.n; j++) {
          const SndNote &nt = d.note[j];
          int ns = smp - nt.at * RATE / 1000, len = nt.dur * RATE / 1000;
          if (ns < 0 || ns >= len) continue;
          float f = nt.f0 + (float)(nt.f1 - nt.f0) * ns / len;
          ph[j] += f / RATE;
          bool wrap = ph[j] >= 1;
          if (wrap) ph[j] -= 1;
          float p = ph[j], w;
          switch (nt.wave) {
            case WV_SQR: w = p < 0.5f ? 0.8f : -0.8f; break;
            case WV_SAW: w = 2 * p - 1; break;
            case WV_TRI: w = p < 0.5f ? 4 * p - 1 : 3 - 4 * p; break;
            case WV_NOISE:
              if (wrap || ns == 0) { seed = seed * 1664525u + 1013904223u; hold[j] = (int32_t)seed / 2147483648.0f; }
              w = hold[j];
              break;
            default: w = sinf(2 * PI * p);
          }
          float t = ns / (float)RATE;
          float env = expf(-t * nt.decay) * (ns < 32 ? ns / 32.0f : 1.0f) * (len - ns < 48 ? (len - ns) / 48.0f : 1.0f);
          sum += w * env * nt.amp * 0.01f;
        }
        float v = sum * amp * SND_GAIN;
        if (v > 32000) v = 32000;
        if (v < -32000) v = -32000;
        buf[i * 2] = buf[i * 2 + 1] = (int16_t)v;
      }
      size_t wrote;
      i2s_channel_write(txh, buf, sizeof(buf), &wrote, 100);
      uint32_t nv = 0;
      if (xTaskNotifyWait(0, 0xFFFFFFFF, &nv, 0) == pdTRUE && nv) { req = nv; break; }   // a newer sound cuts in
    }
  }
}

