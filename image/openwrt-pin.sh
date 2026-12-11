# SPDX-License-Identifier: MPL-2.0
# Pinned OpenWrt source and feed revisions for the Deneb image build.
# Scripts that source this file read these pins.
# shellcheck shell=sh disable=SC2034

OPENWRT_TAG=v25.12.6
OPENWRT_COMMIT=64900e756efa667774214f9c6b17c113222e01f7
OPENWRT_REPO=https://github.com/openwrt/openwrt.git

# Feed commit taken directly from OpenWrt v25.12.6 feeds.conf.default.
# Only the packages feed is enabled; luci, routing, telephony, and video feeds
# are omitted by design.
OPENWRT_PACKAGES_FEED_REPO=https://github.com/openwrt/packages.git
OPENWRT_PACKAGES_FEED_COMMIT=093d551675b1119a06ef224d419905e8d6b2af1a
