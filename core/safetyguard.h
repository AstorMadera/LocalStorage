/*
 * LocalStorage - project folders backup to an external drive
 * File:    safetyguard.h
 * Author:  Astor
 * Created: 04.12.2026   Version: 1.1   Modified: 04.12.2026
 */
#pragma once

#include "types.h"

// Blocks a run on low space and asks for confirmation on mass changes.
namespace SafetyGuard {
constexpr double kChangeThreshold = 0.30;
constexpr int kMinFiles = 20;
constexpr qint64 kSpaceReserve = 64LL * 1024 * 1024;

Verdict check(const Plan &plan, qint64 bytesFree);
}
