/* SPDX-License-Identifier: MPL-2.0 */
#include "sd_card.h"

/* Navigation fixtures use only built-in profiles and must never consult
 * the host's storage. test_material_browser supplies the mounted fixture. */
int deneb_sd_acquire_ready(deneb_sd_lease_t *lease) { (void)lease; return -1; }
int deneb_sd_acquire_action(deneb_sd_lease_t *lease, bool enroll) { (void)lease; (void)enroll; return -1; }
int deneb_sd_pin_approval(void) { return -1; }
bool deneb_sd_approval_current(int pin) { (void)pin; return false; }
bool deneb_sd_lease_current(const deneb_sd_lease_t *lease) { (void)lease; return false; }
void deneb_sd_release(deneb_sd_lease_t *lease) { (void)lease; }
