---
title: Offband firmware manual
---

# Offband firmware manual

Offband adds observer, safety and diagnostic capabilities to MeshCore firmware.
Use this manual to configure your radio and check whether a feature is working.

## Install and update

- [Choose an image, install or update](guides/install-update.md).
- [Download firmware](https://github.com/OffbandMesh/meshcore-firmware/releases).

## Your device

- [Use your GAT562 30S Mesh Kit](guides/gat562-30s.md).
- [Use your MeshSmith Photon-1W](guides/photon-1w.md).
- [Use your QCC badge](guides/qcc-badge.md).
- [Find the QCC badge's parts](guides/qcc-badge-parts.md).
- [Use your SenseCAP MeshTracker X1](guides/meshtracker-x1.md).
- [Use your SenseCAP T1000-E](guides/t1000e.md).
- [Use your Wio Tracker L1 Pro](guides/wio-tracker-l1.md).
- [Use your Wio Tracker L1 Pro 1W](guides/wio-tracker-l1-1w.md).

## Companions

- [See the channels your radio starts with](guides/companion-default-channels.md).
- [Message someone who doesn't have you as a contact yet](guides/companion-dm-introductions.md).
- [Let a companion relay other nodes' traffic](guides/companion-off-grid-repeat.md).
- [Connect a touchscreen radio to Wi-Fi](guides/touchscreen-wifi.md).

## Observers

- [Connect an observer to WiFi](guides/observer-wifi.md).
- [Connect an observer to MQTT](guides/observer-mqtt.md).
- [Choose time and location sharing](guides/observer-location.md).
- [Report the repeaters an observer hears and their regions](guides/observer-neighbors.md).

## Repeaters

- [Get more messages past a busy repeater](guides/repeater-flood-delivery.md).
- [Report a repeater's own regions to CoreScope](guides/repeater-neighbors.md).

## Power, recovery and help

- [Understand low-power boot and recovery](guides/power-and-recovery.md).
- [Collect useful support evidence](guides/support-logs.md).
- [Report a problem](https://github.com/OffbandMesh/meshcore-firmware/issues/new/choose).

## Before you follow a guide

Check each guide's **Applies to** section before following it. A feature available
in a beta or development build is not automatically available in a stable image.
Your board name alone does not identify its role: an observer image and a plain
companion or repeater image can expose different settings.

## Manual coverage

This is a bounded first manual, not a complete command reference or board-support
matrix. The WiFi guide includes stable `offband-v1.4.0` source evidence. The new
journeys name the verified `offband-v1.6.0-beta1` source, explicitly a beta, and
their hardware and app-UI limits. Do not upgrade channels merely to follow a page;
check your installed release before using a feature or command.

These pages are maintained with the firmware source. Read the release named in
each guide and its verification limits; the manual can receive corrections
between firmware releases. Source review and automated documentation checks do
not replace testing instructions with a real radio.

When asking for help, include the board, image role, firmware version, command
and error text. Remove passwords and identifying details before sharing logs
or screenshots.
