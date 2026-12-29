#pragma once
/* host_imu.c */
int imu_wire(const uint8_t *t, size_t tn, uint8_t *r, size_t rn);
int imu_pulses(void);
void imu_tap(int n);
/* host_radio.c: the radio chip's inside, and a phone */
void radio_off(void);
void radio_in(const uint8_t *p, size_t n);
int radio_out(uint8_t *p, size_t n);
bool radio_waits(void);
void radio_tick(void);
void radio_told(const char *line);
bool radio_act(const char *s);
