#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Resolve the image workflow inputs before restoring any build caches.
set -euo pipefail
# Scheduled runs have no dispatch inputs. Use the same full, private build
# and conflict checks as a manual installed layout rehearsal.
if [[ "$EVENT_NAME" == schedule ]]; then
  INSTALLED_LAYOUT=true
fi
if [[ "$INSTALL_CANDIDATE" == true || "$ETHERNET_RAM" == true ]]; then
  if [[ "$INTERACTIVE_RAM" == true || ( "$INSTALL_CANDIDATE" == true && "$ETHERNET_RAM" == true ) ]]; then
    echo "::error::Select only one image profile."
    exit 1
  fi
  INTERACTIVE_RAM=true
fi
# The installable image is the installed layout with a writable firmware
# partition. It shares that profile's conflict checks, and like it keeps
# every output on the runner.
if [[ "$INSTALL_IMAGE" == true ]]; then
  if [[ "$INSTALLED_LAYOUT" == true ]]; then
    echo "::error::Select only one installed profile."
    exit 1
  fi
  INSTALLED_LAYOUT=true
fi
if [[ "$INSTALLED_LAYOUT" == true ]]; then
  if [[ "$INSTALLED_ROOTFS" == true ]]; then
    echo "::error::Select only one installed profile."
    exit 1
  fi
  # Share the filesystem profile's cache and upload exclusions.
  INSTALLED_ROOTFS=true
fi
if [[ "$INSTALLED_ROOTFS" == true && ( "$AVR_PROGRAM" == true || "$AVR_PROBE" == true || "$ASKED_INCREMENTAL" == true || "$STOCK_RAM_VERIFIER" == true || "$INTERACTIVE_RAM" == true ) ]]; then
  echo "::error::The installed filesystem requires a full build with no other profile."
  exit 1
fi
if [[ "$AVR_PROGRAM" == true && ( "$AVR_PROBE" == true || "$ASKED_INCREMENTAL" == true || "$STOCK_RAM_VERIFIER" == true || "$INTERACTIVE_RAM" == true ) ]]; then
  echo "::error::AVR programming requires a full build without other diagnostic profiles."
  exit 1
fi
if [[ "$AVR_PROBE" == true && ( "$ASKED_INCREMENTAL" == true || "$STOCK_RAM_VERIFIER" == true || "$INTERACTIVE_RAM" == true ) ]]; then
  echo "::error::AVR probe requires a full build without other diagnostic profiles."
  exit 1
fi
if [[ "$INTERACTIVE_RAM" == true && ( "$ASKED_INCREMENTAL" == true || "$STOCK_RAM_VERIFIER" == true ) ]]; then
  echo "::error::Interactive RAM requires a full build without the stock verifier."
  exit 1
fi
if [ "$STOCK_RAM_VERIFIER" = "true" ] && [ "$ASKED_INCREMENTAL" = "true" ]; then
  echo "::error::The stock RAM verifier requires a full build."
  exit 1
fi
if [ "$ASKED_INCREMENTAL" = "true" ] && [ "$USE_CACHE" != "true" ]; then
  echo "::error::An incremental build starts from a saved build tree and needs the caches on. Switch \"use_cache\" on, or switch \"incremental\" off."
  exit 1
fi
incremental=false
if [ "$USE_CACHE" = "true" ]; then
  if [ "$EVENT_NAME" = "pull_request" ] || [ "$ASKED_INCREMENTAL" = "true" ]; then
    incremental=true
  fi
fi
{
  echo "cache=$USE_CACHE"
  echo "incremental=$incremental"
  echo "stock_ram_verifier=$STOCK_RAM_VERIFIER"
  echo "avr_probe=$AVR_PROBE"
  echo "avr_program=$AVR_PROGRAM"
  echo "installed_rootfs=$INSTALLED_ROOTFS"
  echo "installed_layout=$INSTALLED_LAYOUT"
  echo "install_image=$INSTALL_IMAGE"
  echo "install_candidate=$INSTALL_CANDIDATE"
  echo "interactive_ram=$INTERACTIVE_RAM"
  echo "ethernet_ram=$ETHERNET_RAM"
} | tee -a "$GITHUB_OUTPUT"
