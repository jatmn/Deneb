/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_CONTROLLER_FAULT_H
#define DENEB_CONTROLLER_FAULT_H

#include "print_state_rules.h"

#include <string.h>

/* Connect v1 stop markers and their UltiMaker 2+ Connect support codes.
 * Neither the service category nor the numerical stop ID is an ER code.
 * Match the native key and the beginning of a controller error, never a
 * mention buried in a file name, command or unrelated diagnostic. */
typedef struct {
    const char *key, *marker, *code, *advice;
    const char *cluster_code, *message;
} deneb_controller_fault_t;

static inline const deneb_controller_fault_t *deneb_controller_fault(const char *key,
                                                                     const char *detail)
{
    static const deneb_controller_fault_t references[] = {
        {"thermal_fault", "EXTRUDER_MAXTEMP_ERROR:0", "ER201", "error.nozzle",
         "UM2C_EXTRUDER_TEMP_ERROR", "ER201 - Nozzle temperature reading invalid"},
        {"thermal_fault", "EXTRUDER_MINTEMP_ERROR:0", "ER201", "error.nozzle",
         "UM2C_EXTRUDER_TEMP_ERROR", "ER201 - Nozzle temperature reading invalid"},
        {"thermal_fault", "HEATER_ERROR:0", "ER202", "error.heater",
         "UM2C_HEATER_ERROR", "ER202 - Print head heating fault"},
        {"thermal_fault", "BED_MAXTEMP_ERROR", "ER203", "error.bed",
         "UM2C_BED_MAXTEMP_ERROR", "ER203 - Build plate temperature fault"},
        {"endstop_fault", "Z_ENDSTOP_ERROR", "ER204", "error.z",
         "UM2C_Z_ENDSTOP_ERROR", "ER204 - Z endstop fault"},
        {"endstop_fault", "XY_ENDSTOP_ERROR", "ER205", "error.xy",
         "UM2C_XY_ENDSTOP_ERROR", "ER205 - X or Y endstop fault"},
        {"marlin_fault", "POSITION_ERROR", "ER206", "error.position",
         "UM2C_POSITION_ERROR", "ER206 - Move outside build volume"},
        {"serial_fault", "SERIAL_INPUT_TIMEOUT", "ER207", "error.serial",
         "UM2C_SERIAL_INPUT_TIMEOUT", "ER207 - Controller communication timed out"},
        {"marlin_fault", "I2C_COMM_ERROR", "ER208", "error.electronics",
         "UM2C_I2C_COMM_ERROR", "ER208 - Controller I2C fault"},
        {"marlin_fault", "PCB INIT: POWERFAIL", "ER209", "error.electronics",
         "UM2C_PCB_INIT", "ER209 - Controller board initialization fault"},
        {"marlin_fault", "PCB INIT: HP output voltage", "ER209", "error.electronics",
         "UM2C_PCB_INIT", "ER209 - Controller board initialization fault"},
        {"marlin_fault", "PCB INIT: Voltage level", "ER209", "error.electronics",
         "UM2C_PCB_INIT", "ER209 - Controller board initialization fault"},
        {"marlin_fault", "PCB INIT: Unsupported board type", "ER209", "error.electronics",
         "UM2C_PCB_INIT", "ER209 - Controller board initialization fault"},
        {"marlin_fault", "POWERFAIL line did not signal good", "ER209", "error.electronics",
         "UM2C_PCB_INIT", "ER209 - Controller board initialization fault"},
        {"marlin_fault", "24V power check failed", "ER210", "error.power",
         "UM2C_POWER_CHECK_FAILED", "ER210 - Power supply check failed"},
        {"marlin_fault", "I2C_BED_COMM_ERROR", "ER211", "error.sensor_link",
         "UM2C_I2C_BED_COMM_ERROR", "ER211 - Temperature sensor communication fault"},
    };
    if (strncmp(detail, "Error:", 6))
        return NULL;
    const char *message = detail + 6;
    message += strspn(message, " \t");
    for (size_t i = 0; i < sizeof(references) / sizeof(references[0]); ++i) {
        const deneb_controller_fault_t *ref = &references[i];
        size_t n = strlen(ref->marker);
        if (!strcmp(key, ref->key) && !strncmp(message, ref->marker, n) &&
            (!message[n] || strchr(": \t\r\n!", message[n])))
            return ref;
    }
    return NULL;
}

/* What to do about a reported fault, as the touchscreen's text key. The Web
 * API sends the part after "error." and the browser has a text for each. */
static inline const char *deneb_fault_advice(const char *key, const char *category,
                                             const char *detail)
{
    const deneb_controller_fault_t *ref = deneb_controller_fault(key, detail);
    if (ref)
        return ref->advice;
    if (!strcmp(key, "controller_unverified"))
        return "error.unverified";
    if (!strcmp(key, "controller_stopped"))
        return "error.stopped";
    if (!strcmp(key, DENEB_PRINT_BED_TIMEOUT))
        return "error.slow_bed";
    if (!strcmp(key, DENEB_PRINT_NOZZLE_TIMEOUT))
        return "error.slow_nozzle";
    if (!strcmp(category, "thermal"))
        return "error.thermal";
    if (!strcmp(category, "motion"))
        return "error.motion";
    if (!strcmp(category, "serial"))
        return "error.serial";
    if (!strcmp(category, "storage"))
        return "error.storage";
    if (!strcmp(category, "command"))
        return "error.command";
    if (!strcmp(category, "firmware"))
        return "error.firmware";
    return "error.other";
}

#endif
