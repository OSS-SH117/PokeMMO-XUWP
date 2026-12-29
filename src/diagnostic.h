// Detailed description of an exception: place, memory access involved, registers and call chain.
#pragma once
#include <string>

#include "image_loader.h"
#include "platform.h"

// Short cause, stable from one run to the next: no absolute addresses, so that three identical failures can be recognized.
std::string describeCrash(const Crash& crash, const Module* client);

// Full details in journal.txt.
void logCrash(const Crash& crash, const Module* client);
