# SPDX-License-Identifier: MPL-2.0
# Selected in the disposable feed before OpenWrt scans package metadata.
# Both RAM profiles keep the controller in status-only mode.
DENEB_RAM_PREVIEW:=OFF
DENEB_INSTALLED:=OFF
DENEB_IMAGE_ADMIN:=$(if $(filter ON,$(DENEB_INSTALLED)),ON,$(DENEB_RAM_PREVIEW))
DENEB_FULL_ADMIN:=$(filter ON-OFF,$(DENEB_IMAGE_ADMIN)-$(DENEB_RAM_PREVIEW))
DENEB_ADMIN_DEPS:=$(if $(filter ON,$(DENEB_IMAGE_ADMIN)),+deneb-dfsvc)
# Only --release-check changes this in the staged feed. Explicitly clear
# the CMake option for every other build, including both RAM profiles.
override DENEB_STABLE_CHECK:=OFF
# Only --controller-repair changes this. Every other installed build gets a
# controller verifier that cannot write.
override DENEB_CONTROLLER_REPAIR:=OFF
override DENEB_RELEASE_OPTION:=-DDENEB_RELEASE_CHECK=$(if $(DENEB_FULL_ADMIN),$(DENEB_STABLE_CHECK),OFF)
