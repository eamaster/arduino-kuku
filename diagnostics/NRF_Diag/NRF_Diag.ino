// NRF_Diag: 2.4 GHz 126-channel RPD sweep diagnostic (requires RF24 library).
#include <SPI.h>
#include <RF24.h>
#include <printf.h>
#if __has_include("config.h")
#include "config.h"
#endif
#ifndef PC_BAUD
#define PC_BAUD 115200
#endif
#ifndef NRF_CE_PIN
#define NRF_CE_PIN 48
#endif
#ifndef NRF_CSN_PIN
#define NRF_CSN_PIN 49
#endif

RF24 radio(NRF_CE_PIN, NRF_CSN_PIN);
uint8_t hits[126];

void setup() {
  Serial.begin(PC_BAUD);
  delay(800);
  printf_begin();
  Serial.println(F("\n=== NRF_Diag ==="));
  bool b = radio.begin();
  Serial.print(F("begin=")); Serial.println(b);
  Serial.print(F("isChipConnected=")); Serial.println(radio.isChipConnected());
  radio.printDetails();
  radio.setAutoAck(false);
  radio.setDataRate(RF24_2MBPS);
  radio.setPALevel(RF24_PA_MIN);
  radio.stopListening();
}

void loop() {
  static uint8_t sweeps = 0;
  for (uint8_t c = 0; c < 126; c++) {
    radio.setChannel(c);
    radio.startListening();
    delayMicroseconds(150);
    if (radio.testRPD()) {
      if (hits[c] < 255) hits[c]++;
    }
    radio.stopListening();
  }
  if (++sweeps >= 100) {
    sweeps = 0;
    Serial.println(F("--- 100 sweeps: ch:hits ---"));
    for (uint8_t c = 0; c < 126; c++) {
      if (hits[c]) {
        Serial.print(c); Serial.print(':'); Serial.print(hits[c]); Serial.print(' ');
        for (uint8_t i = 0; i < hits[c] / 4; i++) Serial.print('#');
        Serial.println();
      }
      hits[c] = 0;
    }
  }
}
