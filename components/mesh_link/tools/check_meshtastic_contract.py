#!/usr/bin/env python3
#
# This file is part of the MeatPi components project.
#
# Copyright (C) 2022-2026 MeatPi Electronics.
# Written by Ali Slim <ali@meatpi.com>
#
# SPDX-License-Identifier: AGPL-3.0-or-later
#
"""check_meshtastic_contract.py: does the official Meshtastic protobuf still
say what mesh_link's C code assumes? (2026-12-10)

Imports the official `meshtastic` python package and checks, in one table,
every field number + wire type, oneof member, enum value, routing error
number and stream constant that the C code relies on. Run it when a new
Meshtastic release comes out:

    pip install --upgrade meshtastic      # or: pip install meshtastic==2.7.9
    python check_meshtastic_contract.py

Exit 0 and the package version when everything matches; exit 1 and one line
per mismatch otherwise.
"""
import sys

try:
    from importlib.metadata import version as _pkg_version
    from meshtastic.protobuf import (config_pb2, mesh_pb2, module_config_pb2,
                                     portnums_pb2)
    import meshtastic.stream_interface as stream
except ImportError as exc:                              # pragma: no cover
    print("cannot import the meshtastic package: %s" % exc)
    print("pip install meshtastic")
    sys.exit(2)

from google.protobuf.descriptor import FieldDescriptor as FD

VARINT, LEN, I32 = 0, 2, 5
# wire type of each protobuf field type
WIRE = {
    FD.TYPE_UINT32: VARINT, FD.TYPE_INT32: VARINT, FD.TYPE_BOOL: VARINT,
    FD.TYPE_ENUM: VARINT, FD.TYPE_UINT64: VARINT,
    FD.TYPE_FIXED32: I32, FD.TYPE_SFIXED32: I32, FD.TYPE_FLOAT: I32,
    FD.TYPE_BYTES: LEN, FD.TYPE_STRING: LEN, FD.TYPE_MESSAGE: LEN,
}

Cfg = config_pb2.Config
Mod = module_config_pb2.ModuleConfig

# (message, field, number, wire type, what in the C code relies on it)
FIELDS = [
    # ToRadio: mesh_link_pb.c ml_pb_frame_*
    (mesh_pb2.ToRadio, "packet", 1, LEN, "pb.c ml_pb_frame_packet"),
    (mesh_pb2.ToRadio, "want_config_id", 3, VARINT, "pb.c ml_pb_frame_want_config"),
    (mesh_pb2.ToRadio, "heartbeat", 7, LEN, "pb.c ml_pb_frame_heartbeat"),
    # FromRadio: pb.c ml_pb_decode, nodecfg.c ml_nodecfg_feed
    (mesh_pb2.FromRadio, "packet", 2, LEN, "pb.c ml_pb_decode"),
    (mesh_pb2.FromRadio, "my_info", 3, LEN, "pb.c ml_pb_decode (ML_FR_MY_INFO)"),
    (mesh_pb2.FromRadio, "config", 5, LEN, "nodecfg.c walk_config"),
    (mesh_pb2.FromRadio, "config_complete_id", 7, VARINT,
     "pb.c ml_pb_decode (ML_FR_CONFIG_COMPLETE)"),
    (mesh_pb2.FromRadio, "rebooted", 8, VARINT, "pb.c ml_pb_decode (ML_FR_REBOOTED)"),
    (mesh_pb2.FromRadio, "moduleConfig", 9, LEN, "nodecfg.c walk_module"),
    (mesh_pb2.FromRadio, "metadata", 13, LEN, "nodecfg.c walk_meta"),
    (mesh_pb2.MyNodeInfo, "my_node_num", 1, VARINT, "pb.c ml_pb_decode my_info"),
    # MeshPacket: pb.c decode_packet + ml_pb_frame_packet
    (mesh_pb2.MeshPacket, "from", 1, I32, "pb.c decode_packet"),
    (mesh_pb2.MeshPacket, "to", 2, I32, "pb.c decode_packet / frame_packet"),
    (mesh_pb2.MeshPacket, "channel", 3, VARINT, "pb.c decode_packet / frame_packet"),
    (mesh_pb2.MeshPacket, "decoded", 4, LEN, "pb.c decode_packet / frame_packet"),
    (mesh_pb2.MeshPacket, "id", 6, I32, "pb.c decode_packet / frame_packet"),
    (mesh_pb2.MeshPacket, "rx_time", 7, I32, "pb.c decode_packet"),
    (mesh_pb2.MeshPacket, "hop_limit", 9, VARINT, "pb.c decode_packet / frame_packet"),
    (mesh_pb2.MeshPacket, "want_ack", 10, VARINT, "pb.c decode_packet / frame_packet"),
    (mesh_pb2.MeshPacket, "hop_start", 15, VARINT, "pb.c decode_packet"),
    (mesh_pb2.MeshPacket, "public_key", 16, LEN, "pb.c decode_packet / frame_packet"),
    (mesh_pb2.MeshPacket, "pki_encrypted", 17, VARINT,
     "pb.c decode_packet / frame_packet"),
    (mesh_pb2.MeshPacket, "transport_mechanism", 21, VARINT,
     "pb.c decode_packet; pki.c ml_pki_refusal_accept (INTERNAL only)"),
    (mesh_pb2.Data, "portnum", 1, VARINT, "pb.c decode_data / frame_packet"),
    (mesh_pb2.Data, "payload", 2, LEN, "pb.c decode_data / frame_packet"),
    (mesh_pb2.Data, "request_id", 6, I32, "pb.c decode_data (the ACK's request id)"),
    (mesh_pb2.Routing, "error_reason", 3, VARINT, "pb.c ml_pb_routing_error"),
    # Config / ModuleConfig sections: nodecfg.c
    (Cfg, "device", 1, LEN, "nodecfg.c walk_config"),
    (Cfg, "power", 3, LEN, "nodecfg.c walk_config"),
    (Cfg, "network", 4, LEN, "nodecfg.c walk_config"),
    (Cfg, "bluetooth", 7, LEN, "nodecfg.c walk_config"),
    (Cfg, "security", 8, LEN, "nodecfg.c walk_config"),
    (Cfg.DeviceConfig, "role", 1, VARINT, "nodecfg.c walk_config (device)"),
    (Cfg.DeviceConfig, "rebroadcast_mode", 6, VARINT, "nodecfg.c walk_config (device)"),
    (Cfg.PowerConfig, "is_power_saving", 1, VARINT, "nodecfg.c walk_config (power)"),
    (Cfg.NetworkConfig, "wifi_enabled", 1, VARINT, "nodecfg.c walk_config (network)"),
    (Cfg.BluetoothConfig, "enabled", 1, VARINT, "nodecfg.c walk_config (bluetooth)"),
    (Cfg.BluetoothConfig, "mode", 2, VARINT, "nodecfg.c walk_config (bluetooth)"),
    (Cfg.SecurityConfig, "admin_key", 3, LEN, "nodecfg.c sec_security"),
    (Cfg.SecurityConfig, "admin_channel_enabled", 8, VARINT, "nodecfg.c sec_security"),
    (Mod, "mqtt", 1, LEN, "nodecfg.c walk_module"),
    (Mod, "store_forward", 4, LEN, "nodecfg.c walk_module"),
    (Mod.MQTTConfig, "enabled", 1, VARINT, "nodecfg.c walk_module (mqtt)"),
    (Mod.StoreForwardConfig, "enabled", 1, VARINT, "nodecfg.c walk_module (s&f)"),
    (Mod.StoreForwardConfig, "is_server", 6, VARINT, "nodecfg.c walk_module (s&f)"),
    (mesh_pb2.DeviceMetadata, "firmware_version", 1, LEN, "nodecfg.c walk_meta"),
]

# (message, oneof name, members that the C code reads out of it)
ONEOFS = [
    (mesh_pb2.FromRadio, "payload_variant",
     ["packet", "my_info", "config", "config_complete_id", "rebooted",
      "moduleConfig", "metadata"], "pb.c ml_pb_decode, nodecfg.c"),
    (Cfg, "payload_variant", ["device", "power", "network", "bluetooth", "security"],
     "nodecfg.c walk_config"),
    (Mod, "payload_variant", ["mqtt", "store_forward"], "nodecfg.c walk_module"),
]

# (enum, member, value, what in the C code relies on it)
ENUMS = [
    (Cfg.DeviceConfig.Role, "CLIENT", 0, "nodecfg.h (role CLIENT, the default)"),
    (Cfg.DeviceConfig.Role, "CLIENT_MUTE", 1, "nodecfg.h ML_ROLE_CLIENT_MUTE"),
    (Cfg.DeviceConfig.Role, "ROUTER", 2, "README (recommended role notes)"),
    (Cfg.DeviceConfig.RebroadcastMode, "ALL", 0, "README (recommended setup)"),
    (Cfg.DeviceConfig.RebroadcastMode, "NONE", 4, "nodecfg.h ML_REBROADCAST_NONE"),
    (Cfg.DeviceConfig.RebroadcastMode, "CORE_PORTNUMS_ONLY", 5,
     "README (recommended setup)"),
    (Cfg.BluetoothConfig.PairingMode, "RANDOM_PIN", 0, "nodecfg.h (mode 0)"),
    (Cfg.BluetoothConfig.PairingMode, "FIXED_PIN", 1, "nodecfg.h (mode 1)"),
    (Cfg.BluetoothConfig.PairingMode, "NO_PIN", 2, "nodecfg.h ML_BT_NO_PIN"),
    (portnums_pb2.PortNum, "TEXT_MESSAGE_APP", 1, "pb.h ML_PORT_TEXT"),
    (portnums_pb2.PortNum, "ROUTING_APP", 5, "pb.h ML_PORT_ROUTING"),
    (portnums_pb2.PortNum, "PRIVATE_APP", 256,
     "report.h ML_PORT_PRIVATE, the report_port default"),
    (mesh_pb2.MeshPacket.TransportMechanism, "TRANSPORT_INTERNAL", 0,
     "pki.c ml_pki_refusal_accept (0 = the node's own, or absent)"),
    (mesh_pb2.MeshPacket.TransportMechanism, "TRANSPORT_LORA", 1,
     "pki.c (everything the node received is not INTERNAL)"),
    (mesh_pb2.MeshPacket.TransportMechanism, "TRANSPORT_MQTT", 5,
     "pki.c (everything the node received is not INTERNAL)"),
    (mesh_pb2.MeshPacket.TransportMechanism, "TRANSPORT_API", 7,
     "pki.c (everything the node received is not INTERNAL)"),
    # Routing.Error: report ACK/NAK path, mesh_link_pki.h
    (mesh_pb2.Routing.Error, "NONE", 0, "pb.c ml_pb_routing_error (an ACK)"),
    (mesh_pb2.Routing.Error, "MAX_RETRANSMIT", 5, "README (routing errors)"),
    (mesh_pb2.Routing.Error, "NO_CHANNEL", 6, "README (routing errors)"),
    (mesh_pb2.Routing.Error, "TOO_LARGE", 7, "README (routing errors)"),
    (mesh_pb2.Routing.Error, "NO_RESPONSE", 8, "README (routing errors)"),
    (mesh_pb2.Routing.Error, "PKI_FAILED", 34, "pki.h ML_ROUTING_PKI_FAILED"),
    (mesh_pb2.Routing.Error, "PKI_UNKNOWN_PUBKEY", 35,
     "pki.h ML_ROUTING_PKI_UNKNOWN_PUBKEY"),
    (mesh_pb2.Routing.Error, "PKI_SEND_FAIL_PUBLIC_KEY", 39,
     "pki.h ML_ROUTING_PKI_SEND_FAIL_PUBKEY"),
]

# stream API constants: pb.c / pb_wire.h / pb.h
CONSTANTS = [
    ("START1", stream.START1, 0x94, "pb_wire.h ML_START1"),
    ("START2", stream.START2, 0xC3, "pb_wire.h ML_START2"),
    ("MAX_TO_FROM_RADIO_SIZE", stream.MAX_TO_FROM_RADIO_SIZE, 512, "pb.h ML_FRAME_MAX"),
]


# the only named PortNum values in 256..511 that mesh_link knows of; the
# report_port setting allows 256..511 except 257 (report.c
# ml_report_port_refused), so a newly assigned number must be looked at
KNOWN_PRIVATE_RANGE = {"PRIVATE_APP": 256, "ATAK_FORWARDER": 257, "MAX": 511}


def check():
    bad = []
    n = 0

    n += 1
    named = {name: num for name, num in portnums_pb2.PortNum.items()
             if 256 <= num <= 511}
    if named != KNOWN_PRIVATE_RANGE:
        bad.append("PortNum 256..511: named values are %s, mesh_link knows %s "
                   "(report_port allows 256..511 except 257: review it)"
                   % (sorted(named.items(), key=lambda kv: kv[1]),
                      sorted(KNOWN_PRIVATE_RANGE.items(), key=lambda kv: kv[1])))

    for msg, name, number, wire, why in FIELDS:
        n += 1
        fld = msg.DESCRIPTOR.fields_by_name.get(name)
        if fld is None:
            bad.append("%s.%s: field missing (%s)" % (msg.DESCRIPTOR.name, name, why))
            continue
        if fld.number != number:
            bad.append("%s.%s: field number is %d, C code uses %d (%s)"
                       % (msg.DESCRIPTOR.name, name, fld.number, number, why))
        got = WIRE.get(fld.type)
        if got != wire:
            bad.append("%s.%s: wire type is %s, C code uses %d (%s)"
                       % (msg.DESCRIPTOR.name, name, got, wire, why))

    for msg, oneof, members, why in ONEOFS:
        n += 1
        one = msg.DESCRIPTOR.oneofs_by_name.get(oneof)
        have = {f.name for f in one.fields} if one is not None else set()
        for m in members:
            if m not in have:
                bad.append("%s oneof %s: member %s missing (%s)"
                           % (msg.DESCRIPTOR.name, oneof, m, why))

    for enum, member, value, why in ENUMS:
        n += 1
        got = enum.DESCRIPTOR.values_by_name.get(member)
        if got is None:
            bad.append("%s.%s: enum value missing (%s)"
                       % (enum.DESCRIPTOR.name, member, why))
        elif got.number != value:
            bad.append("%s.%s: value is %d, C code uses %d (%s)"
                       % (enum.DESCRIPTOR.name, member, got.number, value, why))

    for name, got, want, why in CONSTANTS:
        n += 1
        if got != want:
            bad.append("stream %s: is %#x, C code uses %#x (%s)" % (name, got, want, why))
    return n, bad


def main():
    n, bad = check()
    try:
        ver = _pkg_version("meshtastic")
    except Exception:                                    # pragma: no cover
        ver = "unknown"
    if bad:
        for line in bad:
            print("MISMATCH " + line)
        print("meshtastic %s: %d of %d checks do not match" % (ver, len(bad), n))
        return 1
    print("meshtastic %s: all %d checks match" % (ver, n))
    return 0


if __name__ == "__main__":
    sys.exit(main())
