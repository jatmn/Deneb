# SPDX-License-Identifier: MPL-2.0
# The RAM profile always disables administration. Keep dependency metadata
# and CMake switches derived from the same profile at package scan time.
DENEB_IMAGE_ADMIN:=OFF
DENEB_ADMIN_DEPS:=$(if $(filter ON,$(DENEB_IMAGE_ADMIN)),+deneb-dfsvc)
