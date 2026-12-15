/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_CONFIG_H
#define DENEB_PRINTSVC_CONFIG_H

#define DENEB_PRINTSVC_STATUS_ENDPOINT "tcp://127.0.0.1:5555"
#define DENEB_PRINTSVC_COMMAND_ENDPOINT "tcp://127.0.0.1:5556"
#define DENEB_PRINTSVC_STATUS_TOPIC "10001"
#define DENEB_PRINTSVC_SERIAL_DEVICE "/dev/ttyS1"
#define DENEB_PRINTSVC_SERIAL_BAUD 250000
#define DENEB_PRINTSVC_MACRO_DIR "/etc/deneb/marlindriver/gcode"
#define DENEB_PRINTSVC_MAX_GCODE_LINE 256
#define DENEB_PRINTSVC_MAX_COMMANDS 16
#define DENEB_PRINTSVC_GCODE_QUEUE_COMMANDS 64
#define DENEB_PRINTSVC_SERIAL_LINE 256
#define DENEB_PRINTSVC_SERIAL_WRITE_TIMEOUT_MS 1000
#define DENEB_PRINTSVC_STREAM_WINDOW 4
/* Shared by the installed readback verifier and service startup. */
#define DENEB_MOTION_FW_SHA256 "84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5"
#ifdef DENEB_IMAGE_STORAGE
#define DENEB_MOTION_FW_HEX "/usr/share/deneb/motion-controller/stock/cygnus-marlin.hex"
#else
#define DENEB_MOTION_FW_HEX "/home/atmel_programmer/cygnus-marlin.hex"
#define DENEB_MOTION_FW_PROGRAMMER "/home/atmel_programmer/prog.sh"
#endif
#ifndef DENEB_MOTION_FW_DIR
#define DENEB_MOTION_FW_DIR "/etc/deneb"
#endif
#define DENEB_MOTION_FW_NAME "motion-controller-firmware.sha256"
#ifndef DENEB_MOTION_FW_CACHE
#define DENEB_MOTION_FW_CACHE DENEB_MOTION_FW_DIR "/" DENEB_MOTION_FW_NAME
#endif
#ifndef DENEB_PRINTSVC_DIAGNOSTIC_LOG
#define DENEB_PRINTSVC_DIAGNOSTIC_LOG "/var/log/ultimaker/deneb-printsvc.log"
#endif
#ifndef DENEB_PRINTSVC_DIAGNOSTIC_LOG_FALLBACK
#define DENEB_PRINTSVC_DIAGNOSTIC_LOG_FALLBACK "/tmp/deneb-printsvc.log"
#endif

#endif
