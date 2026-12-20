// src/known_db.h — baza znanych urządzeń zapisana w NVS (przetrwa restart).
#pragma once
#include <stdint.h>
#include "radio.h"

constexpr int SENS_LEVELS = 3;          // daleko / średnio / blisko

void dbLoad();
void dbSave();
void dbClear();

bool dbIsKnown(DevKind kind, const uint8_t mac[6]);
bool dbAdd(DevKind kind, const uint8_t mac[6]);   // true, gdy dodano nowy wpis
int  dbCount();

// Ile urządzeń z losowym, zmiennym adresem (telefony domowników) widać
// jednocześnie przy danym progu czułości. Telefonów z takim adresem nie da się
// rozpoznać po adresie, więc alarm liczy, czy jest ich więcej niż zwykle.
uint8_t dbBaseline(int sens);
void    dbRaiseBaseline(int sens, uint8_t count);

uint8_t dbSensitivity();
void    dbSetSensitivity(uint8_t s);
