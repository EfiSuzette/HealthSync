#pragma once

#include "driver/i2c_master.h"

void max30205_diagnostics_probe(i2c_master_bus_handle_t bus, const char *checkpoint);
void max30205_diagnostics_start(i2c_master_bus_handle_t bus);
