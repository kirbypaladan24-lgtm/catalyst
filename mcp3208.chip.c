#include "wokwi-api.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
  pin_t cs_pin;
  pin_t clk_pin;
  pin_t din_pin;
  pin_t dout_pin;
  uint32_t load_attr;
  uint8_t bit_count;
  uint8_t channel;
  uint16_t sample_val;
} chip_state_t;

static uint16_t generate_sample(uint8_t channel, uint32_t load_mode) {
  double t = (double)get_sim_nanos() / 1e9;
  double omega = 2.0 * M_PI * 60.0; // 60 Hz Philippine grid

  // CH0: ZMPT101B 230V RMS AC Voltage centered at 2048 (1.65V bias)
  if (channel == 0) {
    double v_wave = 2048.0 + 1350.0 * sin(omega * t);
    if (v_wave < 0) v_wave = 0;
    if (v_wave > 4095) v_wave = 4095;
    return (uint16_t)v_wave;
  }

  // CH1: SCT-013-000 (100A/50mA) + 22 Ohm burden (~19.31 ADC counts per Amp RMS)
  if (channel == 1) {
    double i_wave = 2048.0;
    double s = sin(omega * t);

    if (load_mode == 0) {
      // Standby / Phantom Load (~0.04A / ~9W)
      i_wave += 0.8 * s;
    } else if (load_mode == 1) {
      // Electric Kettle (~1500W, 6.52A RMS, PF ~1.00, pure resistive)
      i_wave += 126.0 * s;
    } else if (load_mode == 2) {
      // Electric Stand Fan (~65W, 0.35A RMS, PF ~0.82 inductive lag + 3rd harmonic)
      i_wave += 6.7 * sin(omega * t - 0.61) + 1.1 * sin(3.0 * omega * t);
    } else if (load_mode == 3) {
      // Laptop SMPS Charger (~90W, 0.65A RMS, PF ~0.60 non-linear peak spikes)
      double spike = pow(fabs(s), 7.0) * (s >= 0 ? 1.0 : -1.0);
      i_wave += 26.5 * spike + 4.5 * sin(3.0 * omega * t) + 2.8 * sin(5.0 * omega * t);
    } else if (load_mode == 4) {
      // Kettle + Stand Fan running simultaneously (~1565W)
      i_wave += 126.0 * s + 6.7 * sin(omega * t - 0.61) + 1.1 * sin(3.0 * omega * t);
    }

    if (i_wave < 0) i_wave = 0;
    if (i_wave > 4095) i_wave = 4095;
    return (uint16_t)i_wave;
  }

  return 2048;
}

static void on_cs_change(void *user_data, pin_t pin, uint32_t value) {
  chip_state_t *chip = (chip_state_t *)user_data;
  if (value == LOW) {
    chip->bit_count = 0;
    chip->channel = 0;
    chip->sample_val = 2048;
    pin_write(chip->dout_pin, LOW);
  }
}

static void on_clk_change(void *user_data, pin_t pin, uint32_t value) {
  chip_state_t *chip = (chip_state_t *)user_data;
  if (pin_read(chip->cs_pin) != LOW) {
    return;
  }

  if (value == HIGH) {
    // SPI Mode 0: Sample DIN on rising clock edge
    uint32_t din = pin_read(chip->din_pin);
    if (chip->bit_count == 7) {
      chip->channel |= (din << 2);
    } else if (chip->bit_count == 8) {
      chip->channel |= (din << 1);
    } else if (chip->bit_count == 9) {
      chip->channel |= din;
      uint32_t mode = attr_read(chip->load_attr);
      chip->sample_val = generate_sample(chip->channel, mode);
    }
    chip->bit_count++;
  } else {
    // SPI Mode 0: Shift DOUT out on falling clock edge (bits 12..23 = B11..B0)
    if (chip->bit_count >= 12 && chip->bit_count <= 23) {
      int shift = 23 - chip->bit_count;
      pin_write(chip->dout_pin, (chip->sample_val >> shift) & 1);
    } else {
      pin_write(chip->dout_pin, LOW);
    }
  }
}

void chip_init(void) {
  chip_state_t *chip = malloc(sizeof(chip_state_t));
  chip->cs_pin = pin_init("CS", INPUT_PULLUP);
  chip->clk_pin = pin_init("CLK", INPUT);
  chip->din_pin = pin_init("DIN", INPUT);
  chip->dout_pin = pin_init("DOUT", OUTPUT);
  chip->load_attr = attr_init("loadMode", 1); // Start with Kettle ON
  chip->bit_count = 0;
  chip->channel = 0;
  chip->sample_val = 2048;

  const pin_watch_config_t cs_watch = {
    .edge = BOTH,
    .pin_change = on_cs_change,
    .user_data = chip,
  };
  pin_watch(chip->cs_pin, &cs_watch);

  const pin_watch_config_t clk_watch = {
    .edge = BOTH,
    .pin_change = on_clk_change,
    .user_data = chip,
  };
  pin_watch(chip->clk_pin, &clk_watch);
}