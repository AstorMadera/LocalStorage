/*
 * LocalStorage - project folders backup to an external drive
 * File:    logwiring.h
 * Author:  Astor
 * Created: 12.12.2026   Version: 1.0   Modified: 12.12.2026
 */
#pragma once

class Controller;

namespace logging {

// Writes the controller's events to the diagnostic log (core/logger.h): finished runs with
// their first errors, notifications, connected backup drives, folder moves, engine busy/idle,
// phase and stage changes of each category (only when they change) and ready plans.
// File names appear only in error entries.
void attach(Controller *c);

}
