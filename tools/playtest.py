"""Play test: starts a baked test copy of the game against a tiny local server that drops it straight into the map."""

# The server runs on 127.0.0.1 only and answers just enough of the game's protocol to skip the login and start the map.
# Usage: python playtest.py --install <test copy> --map <level/variant> [--checksums FILE] [--language NAME]
#        [--login-port N] [--lobby-port N] [--match-port N] (0: any free port) [--stdin-control] [--fake-game SECONDS]

import argparse
import asyncio
import base64
import collections
import ctypes
import json
import lzma
import os
import secrets
import socket
import struct
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import resindex
from mapbuild import playmodes
from mapbuild.model import EXIT_CANCELLED, BakeError, Progress, cancel_from_stdin, print_line

MARKER = "VOSTOK_TEST_COPY.txt"  # bake.py marks its test copies with this file
LOCAL_ADDRESS = "127.0.0.1"
PLAYER_NAME = "Mapmaker"
PROFILE_NAME = "Survarium-Vostok-playtest"
UNLIMITED_MATCH_SECONDS = 360000
# The play test's stages. "in the match" is the game's level-loaded message for 0.47 and, for 0.69 (whose local
# match the server never sees), the line GAME_LOG_LEVEL_LOADED in the game's log.
PLAY_STAGES = (
    "server listening",
    "game started",
    "logged in",
    "in the lobby",
    "loading the map",
    "in the match",
    "game closed",
)
# Not confirmed for a local match (seen only in hosted ones): 0.69 logs this when the level's collision world is built.
# Without it the play test stays at "loading the map" until the game is closed.
GAME_LOG_LEVEL_LOADED = b"collision world checksum ="
GAME_LOG_NAME = "game_log.txt"  # in the test copy folder: the 0.69 game's log (-log_to_stdout) of the last play test
# Packet layer: every UDP packet carries a 9-bit sequence number, the last sequence received and bits for the
# packets before it (acknowledgements); unacknowledged packets are sent again after RESEND_SECONDS.
TICK_SECONDS = 0.05
RESEND_SECONDS = 0.5
PEER_TIMEOUT_SECONDS = 30
CHUNK_SIZE = 1000  # longer messages are split into numbered parts of this size
GAME_END_SECONDS = 10  # a stopped game is waited for this long
STUB_TIMEOUT_SECONDS = 20  # the fake game gives up when a server reply takes longer
SEQUENCE_COUNT = 512
NOTHING_RECEIVED_YET = 0x1FF  # the acknowledged sequence sent before anything arrived
SOCKET_OPTION_CONNECTION_RESET = 0x9800000C  # SIO_UDP_CONNRESET: Windows option, see connection_made

# Login messages (TCP). The game wants a public key in DER (the standard binary encoding of an RSA key); a
# placeholder key is enough, because the password is not checked.
LOGIN_SIGN_IN = 0x01
LOGIN_PASSWORD = 0x02
LOGIN_SUCCESS = 0x0B
LOGIN_PASSWORD_REQUEST = 0x0D
DER_INTEGER = 0x02
DER_SEQUENCE = 0x30
PLACEHOLDER_KEY_MODULUS = (1 << 1023) | 0x5D
PLACEHOLDER_KEY_EXPONENT = 65537

# Packet layer control messages.
PACKET_DISCONNECT = 0xFA
PACKET_DISCONNECT_REPLY = 0xFB
PACKET_KEEP_ALIVE = 0xFC
PACKET_CLOSE = 0xFD
PACKET_SPLIT_MESSAGE = 0xFF

# Lobby message types (UDP).
LOBBY_SIGN_IN = 0x2E
LOBBY_PLAY = 0x2F
LOBBY_CLIENT_STATE = 0x48
LOBBY_SIGNED_IN = 0x80
LOBBY_MATCH_ADDRESS = 0x82
LOBBY_MATCHMAKING = 0x85
LOBBY_PROFILE = 0x87
LOBBY_INVENTORY = 0x89
LOBBY_MONEY = 0x8B
LOBBY_PLAYER_NAME = 0x8F
LOBBY_REPUTATIONS = 0x92
LOBBY_TUTORIALS = 0x9D
CLIENT_STATE_BACK_IN_LOBBY = 0x0F
MATCHMAKING_IDLE = 0
MATCHMAKING_FOUND = 2

# Match message types (UDP, 0.47).
MATCH_HELLO = 0xC9
MATCH_JOIN = 0xCA
MATCH_LEVEL_LOADED = 0xCB
MATCH_PORT_RANGE = 0xDC
MATCH_OPTIONS = 0xDD
MATCH_WORLD = 0xDE

# Message numbering: "ordered" and "unique" messages carry a number (one counter per kind) so that a resent
# copy is recognised; other messages carry none. These sets say which lobby message types carry which (0.47).
LOBBY_ORDERED_MESSAGES = {
    *range(0x83, 0x99),
    0x9B,
    0x9C,
    0x9D,
    0x9F,
    0xA1,
    0xA2,
    *range(0xA5, 0xAC),
    0xB0,
    0xB2,
    0xB3,
    0xB5,
    0xB6,
    0xB8,
}
LOBBY_UNIQUE_MESSAGES = {
    *range(0x2E, 0x36),
    *range(0x37, 0x3C),
    *range(0x45, 0x5F),
    0x80,
    0x81,
    0x82,
    0x9A,
    0x9E,
    0xAD,
    0xAE,
    0xAF,
    0xB1,
    0xB7,
    *range(0xB9, 0xC2),
}
MATCH_MESSAGE_NUMBERING = {
    0xD4: "ordered",
    0xF2: "ordered",
    0xDD: "unique",
    0xDE: "unique",
    0xF1: "unique",
    0xF5: "unique",
}
# Match message types whose size is fixed (no size byte when several messages share a packet).
MATCH_FIXED_SIZES = {
    0xC9: 10,
    0xCA: 4,
    0xCB: 5,
    0xCC: 10,
    0xCD: 11,
    0xCE: 12,
    0xCF: 5,
    0xD0: 3,
    0xD1: 1,
    0xD2: 0,
    0xD3: 0,
    0xD4: 74,
    0xD6: 1,
}

# 0.69: the local match start message and its option header, and 0.69's message numbering sets.
LOBBY_REQUEST_SUCCEEDED = 0x83
LOBBY_LOCAL_MATCH = 0x5B
LOCAL_MATCH_KIND = 1
LOCAL_MATCH_OPTIONS_HEADER = struct.pack("<HHBBIBBBBBB", 5000, 250, 50, 1, 0xFFFFFFFF, 0, 1, 0, 0, 0, 0)
OPTIONS_DICTIONARY_SIZE = 0x44800
ACCOUNT_ID_069 = 1001
LOBBY_ORDERED_MESSAGES_069 = {
    *range(0x83, 0x9A),
    0x9B,
    0x9C,
    0x9D,
    0x9F,
    0xA0,
    0xA1,
    *range(0xA4, 0xAC),
    0xB0,
    0xB2,
    0xB3,
    0xB5,
    0xB6,
    0xB8,
}
LOBBY_UNIQUE_MESSAGES_069 = {
    *range(0x2E, 0x36),
    *range(0x37, 0x3C),
    *range(0x45, 0x61),
    0x62,
    0x80,
    0x81,
    0x82,
    0x9A,
    0x9E,
    0xAD,
    0xAE,
    0xAF,
    0xB1,
    0xB7,
    *range(0xB9, 0xC0),
    0xC1,
    0xC2,
}

# The fixed player of a 0.47 play test: account, money and starter kit.
ACCOUNT_ID = 1
MATCH_ID = 1
SILVER = 5000
GOLD = 500
PLAYER_SLOTS = 20
FULL_CONDITION = 1_000_000
ITEM_INSTANCE_BASE = 0x100000
SLOTS_FILLED_BY_ITEM_TYPE = {8, 9, *range(11, 18)}
StarterItem = collections.namedtuple("StarterItem", "instance_id dictionary_id amount stackable slot")
STARTER_ITEMS = [
    StarterItem(1, 106, 1, False, 7),
    StarterItem(2, 18, 1, False, 10),
    StarterItem(3, 50, 200, True, 8),
    StarterItem(4, 1178, 50, True, 9),
    StarterItem(5, 66, 2, True, 13),
    StarterItem(6, 5, 1, True, 14),
    StarterItem(7, 219, 2, True, 15),
    StarterItem(8, 31, 1, False, 2),
    StarterItem(9, 45, 1, False, 4),
    StarterItem(10, 37, 1, False, 6),
]
# Recorded data (LZMA-compressed, base85 text): the world state at a team match's start (0.47), and the lobby
# messages a 0.69 player profile is made of (each: type byte, 4-byte size, body; the last one is the players).
TEAM_MATCH_START_WORLD = lzma.decompress(
    base64.b85decode(
        "{Wp48S^xk9=GL@E0stWa8~^|S5YJf5;1LT08C?KC2|O5JDnJ+rL-TH!<$L"
        "Nvp9K;nXIV>(=F2F){^e*)DAb0(M!D3dPR5|>CBf$}2=Xx2T>I!M#I}UBq"
        "k?qY;-cx@b=-DGX?eCOev><bwIX^TJ7axYq{eZU@bnNM$IvKp;>2#Y!+xF"
        "?*cj-6FMHDAQD6Yt11PU3NfNtVcveVoaV~-1(_#OkG5}qe39%P^c&7eJ|4"
        "?aBhDc|ZNZRN8A|d8lZ6MWX)k977QxOG#XibNf-@17uj{^@5lS>m74lz|U"
        "{FjSS_(W=q>2RCUb6p@`bhT*!fD9e5o*lsG^1^PF$DT}GS+2Q-$hFf02JG"
        "I-F_Z}MLXcwNL0VyTyA7{bb(yPR8!$A(wXYW#I%LQ(wrd~u2@*8Z7QKAm("
        "I=pmbiw^2h_+S<G*sOd)$4@@SE`c}AG)%Bpz=pk{wq8Bg9=sYMCmA%W?o|"
        "uZFmFx3dBbs@}9auz8<{ZBInbmk)*EU{Y(?9z1{?j1G!{JPK2?)pme~I{&"
        "4RQ>kH7hm({*SdQtLW=}wRvNh*SvrY6hRlkl%oxKF)<b(e_a^x8s&V@ZlB"
        "jbvhFBSEY;4<`pjpIK<YAb$zx|NA{LOS4b)9W2C5Zh$#WEgf<uPS7I!FH8"
        "%RjDaUfB;6@K<XE^$vqiDns@-*24+=3|7MEl*2OM;yY}}DUfGsFAF>`|>$"
        "imqDE0<kd_5+x(lhVXsrUmB;VH>OIiR+3ZoJc%Y0@hOi=a8l`fbUYU@L%J"
        "Ob!yjrkXS70Tzi!)Gj+un3q}&}!}rYvEDab9FbGD#(^vT0F}jH${;7kf$J"
        "H|g&KD!?Bso#X#s$CHbrb70W4b!JSCbzD0KWeQX<146+6V|2M!*vDJjO2H"
        "gV3S6kR>b{A--B|R^AW_jb8(y9Fgy+qWM17`>rWBrL4Qw9EW8zCm2K*h-%"
        "IX8SgL!D&})C$yxl`?LKj{{-+HDTEpA!y6{p_jMNavv#FOg9rwO*--*Ibj"
        "~X9L`5+YptMo6*Ogqp`vO$a*PUVAhW~VtJoUi1$!|zrA00000K`6A{8f-9"
        "400FfIj3NL4wm4LpvBYQl0ssI200dcD"
    )
)

PROFILE_069 = lzma.decompress(
    base64.b85decode(
        "{Wp48S^xk9=GL@E0stWa8~^|S5YJf5;0I#?>RkXp1-u!2Cca450!wTjGH&"
        "eH^U+@LE8<uXEa(N^LPy-;6^x~vl|#M181E5FGQ8;r;v{9LYvOaEEcLQla"
        "J;GEa@iZT?bv+N0@((k%g{npyfCS6Kl@RE%E4`_`nz%<IvPRmnE1%(*X5@"
        "7AFh{{!P4LmP1?+TG608`g}D^9clWc@{YJ9el9;)qYsL1idaFf8$p^j2XW"
        "RkA^OwlV9dAw3M=pKmuu1{j-o@L8J`QKmcL8mDpjqBV(LW+m*3@Z}-QQWc"
        "k*dx0Qcx7|Cj(XL`Rkz&@Qx@`rX+mt**#hQqn$nZ#*sIPMjqUmu>%=JJk&"
        "Ix6ezBi6I4C|=!mMgA*-1?Asm}&So&i2J^Qwrwv?3R#!W+sczs&dsu?!Dp"
        "rNX)gYuLx;H}$4atmh?KErqs!IYD#^KkmVcf+1pF-1EklVno<;d>haxN$S"
        "aeJ1a@I%wCw#U8*px`R~~SI#BEQj@iI%(v-{!V`US{MvtRq?Fa3e$ZyeZg"
        "a0jx9bf`kiDR1zvl<Lgo$91&^NKPNib2vX<_`T=ydLYUjD-77Pxo^n0C~W"
        "6%--3_>*bn2Jzvas8D_R1fIGbOPoeMsF`v^8G;4)B3Segg#X-hT}6isb^"
        "#Yu4~UU*LSu-<00000uaQKKZWqu!00D*s<PHD;y?(!~vBYQl0ssI200dcD"
    )
)


def der_element(tag, body):
    """Returns one DER element: tag, length, body."""
    if len(body) < 0x80:
        length = bytes([len(body)])
    else:
        length = b"\x82" + len(body).to_bytes(2, "big")
    return bytes([tag]) + length + body


def der_integer(value):
    """Returns a DER integer."""
    return der_element(DER_INTEGER, value.to_bytes((value.bit_length() + 8) // 8, "big"))


def short_string(text):
    """Returns text as the game's short string: one length byte, then the bytes."""
    encoded = text.encode()
    return bytes([len(encoded)]) + encoded


def compressed(data):
    """Returns data compressed the way the lobby expects (raw LZMA2, 4 KB dictionary)."""
    return lzma.compress(
        data,
        format=lzma.FORMAT_RAW,
        filters=[{"id": lzma.FILTER_LZMA2, "dict_size": 4096}],
    )


def item_record(item_id, item):
    """Returns one inventory item: id, type, condition (or count when stackable), padding."""
    condition_or_count = item.amount if item.stackable else FULL_CONDITION
    record = struct.pack("<IHI", item_id, item.dictionary_id, condition_or_count)
    if not item.stackable:
        record += bytes(8)
    return record + bytes(7)


def loadout_id():
    """Returns the id of the player's only loadout."""
    return ACCOUNT_ID << 4 | 1


def player_block():
    """Returns the fixed player's description: name, account, loadout and starter items."""
    block = b"\0" + short_string(PLAYER_NAME) + short_string("")
    block += struct.pack("<QIIIBBBBB", ACCOUNT_ID, 0, 0, 0xFFFFFFFF, 0, 0, 0, 1, len(STARTER_ITEMS))
    slot_mask = sum(1 << item.slot for item in STARTER_ITEMS)
    block += struct.pack("<BBI", 0, 1, loadout_id()) + short_string("Starter kit") + struct.pack("<I", slot_mask)
    items_by_slot = sorted(enumerate(STARTER_ITEMS), key=lambda numbered: numbered[1].slot)
    for item_index, item in items_by_slot:
        block += struct.pack("<HH", item_index, item.amount)
    block += bytes(20)
    for item in STARTER_ITEMS:
        if item.slot in SLOTS_FILLED_BY_ITEM_TYPE:
            block += item_record(item.dictionary_id, item)
        else:
            block += item_record(ITEM_INSTANCE_BASE + item.instance_id, item)
    return block


def empty_player_block():
    """Returns the description of an empty player slot."""
    return b"\0" + short_string("") + short_string("") + struct.pack("<QIIIBBBBB", 0, 0, 0, 0xFFFFFFFF, 0, 0, 0, 0, 0)


def lobby_sign_in_replies():
    """Returns the lobby messages (type, payload) that answer a 0.47 sign-in."""
    inventory = compressed(b"".join(item_record(ITEM_INSTANCE_BASE + item.instance_id, item) for item in STARTER_ITEMS))
    return [
        (LOBBY_SIGNED_IN, b"\0\0" + struct.pack("<QIB", ACCOUNT_ID, 0, 0) + bytes(8)),
        (LOBBY_PLAYER_NAME, b"\0" + short_string(PLAYER_NAME)),
        (LOBBY_INVENTORY, struct.pack("<II", len(STARTER_ITEMS), len(inventory)) + inventory),
        (LOBBY_PROFILE, player_block() + struct.pack("<IIBIII", 1, loadout_id(), 0, 0, 0, 0)),
        (LOBBY_MATCHMAKING, bytes([MATCHMAKING_IDLE])),
        (LOBBY_MONEY, struct.pack("<6I", SILVER, GOLD, 0, 0, 0, 0)),
        (LOBBY_REPUTATIONS, struct.pack("<BBIIIB", 0, 1, 0, 0, 0, 0)),
        (LOBBY_TUTORIALS, struct.pack("<BIIBH", 0, 0xFFFFFFFF, 0, 1, 0)),
    ]


def match_options(map_name):
    """Returns the compressed match options: all player slots, match settings and the map."""
    players = player_block() + empty_player_block() * (PLAYER_SLOTS - 1)
    settings = struct.pack("<HBIIH", 5000, 1, MATCH_ID, 0, 1)
    return compressed(players + settings + short_string(map_name) + bytes(80))


def lobby_message_numbering(message_type):
    """Returns how a 0.47 lobby message type is numbered: "ordered", "unique" or None."""
    if message_type in LOBBY_ORDERED_MESSAGES:
        return "ordered"
    if message_type in LOBBY_UNIQUE_MESSAGES:
        return "unique"
    return None


def lobby_message_numbering_069(message_type):
    """Returns how a 0.69 lobby message type is numbered: "ordered", "unique" or None."""
    if message_type in LOBBY_ORDERED_MESSAGES_069:
        return "ordered"
    if message_type in LOBBY_UNIQUE_MESSAGES_069:
        return "unique"
    return None


def profile_069():
    """Returns (the recorded 0.69 sign-in messages, the players block for the local match)."""
    messages = []
    position = 0
    while position < len(PROFILE_069):
        message_type, size = struct.unpack_from("<BI", PROFILE_069, position)
        position += 5
        messages.append((message_type, PROFILE_069[position : position + size]))
        position += size
    return messages[:-1], messages[-1][1]


def local_match_start(map_name, project, players):
    """Returns the 0.69 lobby message that starts a local match on the map."""
    options = LOCAL_MATCH_OPTIONS_HEADER + short_string(map_name) + short_string(project) + players
    packed = lzma.compress(
        options,
        format=lzma.FORMAT_RAW,
        filters=[{"id": lzma.FILTER_LZMA2, "dict_size": OPTIONS_DICTIONARY_SIZE}],
    )
    return struct.pack("<BBI", LOBBY_LOCAL_MATCH, LOCAL_MATCH_KIND, len(packed)) + packed


class Peer:
    """One game connection on the UDP packet layer: sequences, acknowledgements, resends, message parts."""

    def __init__(self, address, transport, numbering, fixed_sizes):
        self.address = address
        self.transport = transport
        self.numbering = numbering
        self.fixed_sizes = fixed_sizes
        self.next_sequence = 0
        self.remote_sequence = None
        self.received_history = 0
        self.next_message_number = {"ordered": 0, "unique": 0}
        self.unacknowledged = {}
        self.seen_messages = collections.deque(maxlen=128)
        self.last_heard = time.monotonic()
        self.last_sent = self.last_heard
        self.owes_acknowledgement = False

    def send_packet(self, body):
        """Sends one packet with the next sequence number and the acknowledgements; returns its sequence."""
        # Header: sequence low byte, acknowledged low byte, flags (history bits, the two high bits).
        sequence = self.next_sequence
        self.next_sequence = (sequence + 1) % SEQUENCE_COUNT
        acknowledged = NOTHING_RECEIVED_YET if self.remote_sequence is None else self.remote_sequence
        history_bits = sum(0x40 >> age for age in range(4) if self.received_history >> age & 1)
        flags = history_bits | (acknowledged >> 8 & 1) << 2 | (sequence >> 8 & 1) << 1
        self.transport.sendto(bytes([sequence & 0xFF, acknowledged & 0xFF, flags]) + body, self.address)
        self.last_sent = time.monotonic()
        self.owes_acknowledgement = False
        return sequence

    def send(self, message_type, payload):
        """Sends a message: numbered if its type is, split into parts if it is long; kept until acknowledged."""
        numbering = self.numbering(message_type)
        header = [message_type]
        if numbering:
            header.append(self.next_message_number[numbering])
            self.next_message_number[numbering] = (header[1] + 1) & 0xFF
        chunks = [payload[start : start + CHUNK_SIZE] for start in range(0, len(payload), CHUNK_SIZE)] or [b""]
        for chunk_index, chunk in enumerate(chunks):
            packet_body = bytes(header)
            if len(chunks) > 1:
                position = [chunk_index, len(chunks)] if chunk_index == 0 else [chunk_index]
                packet_body = bytes([PACKET_SPLIT_MESSAGE]) + packet_body + bytes(position)
            packet_body += chunk
            self.unacknowledged[self.send_packet(packet_body)] = (packet_body, time.monotonic())

    def receive(self, datagram):
        """Reads one packet: updates acknowledgements and returns its new messages as (type, payload)."""
        # The flags byte may continue at the packet's end (bit 0x80 set: another flag byte follows).
        flag_bytes = [datagram[2]]
        body_end = len(datagram)
        while flag_bytes[-1] & 0x80:
            body_end -= 1
            flag_bytes.append(datagram[body_end])
        flags = flag_bytes[-1]
        sequence = datagram[0] | (flags >> 1 & 1) << 8
        acknowledged = datagram[1] | (flags >> 2 & 1) << 8
        holds_several_messages = flags & 1

        # Drop the packets the other side acknowledged.
        packets_back = 0
        for flag_byte in flag_bytes:
            bit_count = 7 if flag_byte & 0x80 else 4
            for bit_index in range(bit_count):
                if flag_byte & (0x40 >> bit_index):
                    self.unacknowledged.pop((acknowledged - packets_back - bit_index) % SEQUENCE_COUNT, None)
            packets_back += bit_count

        # Remember what we received, for our own acknowledgements.
        if self.remote_sequence is None:
            self.remote_sequence = sequence
            self.received_history = 1
        elif 0 < (sequence - self.remote_sequence) % SEQUENCE_COUNT < 256:
            step = (sequence - self.remote_sequence) % SEQUENCE_COUNT
            self.received_history = (self.received_history << step | 1) & 0xFFFF
            self.remote_sequence = sequence
        elif (self.remote_sequence - sequence) % SEQUENCE_COUNT < 16:
            self.received_history |= 1 << (self.remote_sequence - sequence) % SEQUENCE_COUNT
        self.last_heard = time.monotonic()
        self.owes_acknowledgement = True

        # Split the body into messages, skipping numbered messages already seen (resent copies).
        body = datagram[3:body_end]
        if body and PACKET_DISCONNECT <= body[0] <= PACKET_CLOSE:
            return [(body[0], b"")]
        messages = []
        position = 0
        while position < len(body):
            message_type = body[position]
            position += 1
            is_split = message_type == PACKET_SPLIT_MESSAGE
            if is_split:
                message_type = body[position]
                position += 1
            numbering = self.numbering(message_type)
            message_key = (numbering, body[position] if numbering else None)
            if numbering:
                position += 1
            if is_split:
                position += 2 if body[position] == 0 else 1
            size = self.fixed_sizes.get(message_type)
            if not holds_several_messages:
                size = len(body) - position
            elif size is None:
                size = body[position]
                position += 1
                if size == 0xFF:
                    size = body[position] | body[position + 1] << 8
                    position += 2
            if numbering is None or message_key not in self.seen_messages:
                messages.append((message_type, body[position : position + size]))
            if numbering:
                self.seen_messages.append(message_key)
            position += size
        return messages

    def tick(self):
        """Resends unacknowledged packets and sends a keep-alive when an acknowledgement is due."""
        now = time.monotonic()
        for sequence, (packet_body, sent_time) in list(self.unacknowledged.items()):
            if now - sent_time > RESEND_SECONDS:
                del self.unacknowledged[sequence]
                self.unacknowledged[self.send_packet(packet_body)] = (packet_body, now)
        if self.owes_acknowledgement or now - self.last_sent > RESEND_SECONDS:
            self.send_packet(bytes([PACKET_KEEP_ALIVE]))


class PacketServer(asyncio.DatagramProtocol):
    """A UDP server that keeps a Peer per address and passes each message to a handler."""

    def __init__(self, handler, numbering, fixed_sizes):
        self.handler = handler
        self.numbering = numbering
        self.fixed_sizes = fixed_sizes
        self.peers = {}

    def connection_made(self, transport):
        """Keeps the socket and turns off Windows' UDP reset error, so one closed game does not stop the server."""
        self.transport = transport
        keep_receiving_after_failed_send = ctypes.c_int(0)
        ctypes.windll.ws2_32.WSAIoctl(
            transport.get_extra_info("socket").fileno(),
            SOCKET_OPTION_CONNECTION_RESET,
            ctypes.byref(keep_receiving_after_failed_send),
            4,
            None,
            0,
            ctypes.byref(ctypes.c_ulong()),
            None,
            None,
        )

    def datagram_received(self, datagram, address):
        """Handles one packet: finds the peer, answers disconnects, passes the messages on."""
        peer = self.peers.get(address)
        if peer is None:
            peer = Peer(address, self.transport, self.numbering, self.fixed_sizes)
            self.peers[address] = peer
        try:
            messages = peer.receive(datagram)
        except IndexError:
            return
        for message_type, payload in messages:
            if message_type in (PACKET_DISCONNECT, PACKET_CLOSE):
                peer.send_packet(bytes([PACKET_DISCONNECT_REPLY]))
                del self.peers[address]
                return
            if message_type < PACKET_DISCONNECT:
                self.handler(peer, message_type, payload)
        peer.tick()

    def tick(self):
        """Drops silent peers and ticks the others."""
        for address, peer in list(self.peers.items()):
            if time.monotonic() - peer.last_heard > PEER_TIMEOUT_SECONDS:
                del self.peers[address]
            else:
                peer.tick()


class Stages:
    """Reports the play test's stages (PLAY_STAGES) in order; a stage already passed is not reported again."""

    def __init__(self, out=print_line):
        self.progress = Progress(0, out=out, stages=PLAY_STAGES)
        self.reached_index = -1

    def reach(self, name):
        """Reports a stage, unless it or a later one was reached already."""
        index = PLAY_STAGES.index(name)
        if index > self.reached_index:
            self.reached_index = index
            self.progress.stage(name)

    def reached(self, name):
        """True when the stage (or a later one) was reached."""
        return self.reached_index >= PLAY_STAGES.index(name)


class GameLog:
    """Follows the game's log file for the line that says its level is loaded (a 0.69 local match)."""

    def __init__(self, path):
        """Names the log file (the game writes it; it may not exist yet)."""
        self.path = path
        self.position = 0
        self.tail = b""  # the end of what was read, so a line split between two reads is still found

    def level_loaded(self):
        """Reads what the game wrote since the last call; True when the level-loaded line is among it."""
        try:
            with open(self.path, "rb") as log_file:
                log_file.seek(self.position)
                data = log_file.read()
        except OSError:
            return False
        self.position += len(data)
        text = self.tail + data
        self.tail = text[-len(GAME_LOG_LEVEL_LOADED) :]
        return GAME_LOG_LEVEL_LOADED in text


class Playtest:
    """The local login, lobby and match servers of one play test."""

    def __init__(self, map_name, map_checksum, login_port, lobby_port, match_port, project=None, stages=None):
        """The map, its checksum (0.47), the ports (0: any free one), the 0.69 project and the stage reporter."""
        self.map_name = map_name
        self.map_checksum = map_checksum
        self.login_port = login_port
        self.lobby_port = lobby_port
        self.match_port = match_port
        self.project = project
        self.stages = stages or Stages(out=lambda line: None)
        if project:
            self.sign_in_messages, players = profile_069()
            self.local_match = local_match_start(map_name, project, players)

    async def login(self, reader, writer):
        """Answers the login connection: a key request, then success with the lobby's address."""

        def send(message):
            """Sends one login message with its size (one byte, or 0 and four bytes)."""
            if len(message) < 0x100:
                writer.write(bytes([len(message)]) + message)
            else:
                writer.write(b"\0" + struct.pack("<I", len(message)) + message)

        try:
            while True:
                size = (await reader.readexactly(1))[0]
                if size == 0:
                    size = struct.unpack("<I", await reader.readexactly(4))[0]
                message = await reader.readexactly(size)
                if message[0] == LOGIN_SIGN_IN:
                    public_key = der_element(
                        DER_SEQUENCE,
                        der_integer(PLACEHOLDER_KEY_MODULUS) + der_integer(PLACEHOLDER_KEY_EXPONENT),
                    )
                    send(
                        bytes([LOGIN_PASSWORD_REQUEST, 0, 0])
                        + struct.pack("<I", len(public_key))
                        + public_key
                        + struct.pack("<I", secrets.randbits(32))
                    )
                elif message[0] == LOGIN_PASSWORD:
                    lobby_address = socket.inet_aton(LOCAL_ADDRESS)[::-1]
                    if self.project:
                        account_and_address = struct.pack("<I", ACCOUNT_ID_069) + lobby_address
                        send(bytes([LOGIN_SUCCESS, 0]) + account_and_address + struct.pack("<H", self.lobby_port))
                    else:
                        account_and_address = struct.pack("<I", ACCOUNT_ID) + lobby_address
                        send(bytes([LOGIN_SUCCESS, 0]) + account_and_address + struct.pack("<HB", self.lobby_port, 1))
                    print_line("the game signed in")
                    self.stages.reach("logged in")
                await writer.drain()
        except (asyncio.IncompleteReadError, ConnectionError):
            writer.close()

    def offer_match(self, peer):
        """Tells a 0.47 game that a match was found and where it runs."""
        peer.send(LOBBY_MATCHMAKING, struct.pack("<BIIB", MATCHMAKING_FOUND, MATCH_ID, 0, 0))
        connection_key = secrets.randbits(32) | 1
        peer.send(
            LOBBY_MATCH_ADDRESS,
            short_string(LOCAL_ADDRESS) + struct.pack("<HIBI", self.match_port, MATCH_ID, 0, connection_key),
        )

    def lobby(self, peer, message_type, payload):
        """Handles a 0.47 lobby message: sign-in, play, back in the lobby."""
        if message_type == LOBBY_SIGN_IN:
            for reply in lobby_sign_in_replies():
                peer.send(*reply)
            self.offer_match(peer)
            print_line(f"lobby open, starting {self.map_name}")
            self.stages.reach("in the lobby")
        elif message_type == LOBBY_PLAY:
            self.offer_match(peer)
        elif message_type == LOBBY_CLIENT_STATE and payload[:1] == bytes([CLIENT_STATE_BACK_IN_LOBBY]):
            peer.send(LOBBY_MATCHMAKING, bytes([MATCHMAKING_IDLE]))
            print_line("back in the lobby: PLAY starts the map again")

    def lobby_069(self, peer, message_type, payload):
        """Handles a 0.69 lobby message: sign-in or play starts the local match (the game then loads the map)."""
        if message_type == LOBBY_SIGN_IN:
            for reply in self.sign_in_messages:
                peer.send(*reply)
            self.stages.reach("in the lobby")
            peer.send(LOBBY_REQUEST_SUCCEEDED, self.local_match)
            print_line(f"lobby open, starting {self.project}")
            self.stages.reach("loading the map")
        elif message_type in (LOBBY_PLAY, LOBBY_LOCAL_MATCH):
            peer.send(LOBBY_REQUEST_SUCCEEDED, self.local_match)
            print_line(f"starting {self.project} again")

    def match(self, peer, message_type, payload):
        """Handles a 0.47 match message: hello, join, level loaded (then the world is sent)."""
        if message_type == MATCH_HELLO:
            peer.send(MATCH_PORT_RANGE, struct.pack("<HH", self.match_port, self.match_port))
        elif message_type == MATCH_JOIN:
            player_slot = 0
            peer.send(MATCH_OPTIONS, struct.pack("<BI", player_slot, self.map_checksum) + match_options(self.map_name))
            self.stages.reach("loading the map")
        elif message_type == MATCH_LEVEL_LOADED:
            world_time = struct.unpack_from("<I", TEAM_MATCH_START_WORLD)[0]
            peer.send(MATCH_WORLD, struct.pack("<IIB", world_time, 0, 0) + TEAM_MATCH_START_WORLD)
            print_line("in the match (no time limit): close the game to end the play test")
            self.stages.reach("in the match")

    async def serve(self):
        """Opens the servers (a port of 0 becomes a free one, kept in the port's field); returns the ones to tick."""
        loop = asyncio.get_running_loop()
        login_server = await asyncio.start_server(self.login, LOCAL_ADDRESS, self.login_port)
        self.login_port = login_server.sockets[0].getsockname()[1]
        lobby_server = PacketServer(
            self.lobby_069 if self.project else self.lobby,
            lobby_message_numbering_069 if self.project else lobby_message_numbering,
            {},
        )
        transport, _ = await loop.create_datagram_endpoint(
            lambda: lobby_server, local_addr=(LOCAL_ADDRESS, self.lobby_port)
        )
        self.lobby_port = transport.get_extra_info("sockname")[1]
        if self.project:
            return [lobby_server]
        match_server = PacketServer(self.match, MATCH_MESSAGE_NUMBERING.get, MATCH_FIXED_SIZES)
        transport, _ = await loop.create_datagram_endpoint(
            lambda: match_server, local_addr=(LOCAL_ADDRESS, self.match_port)
        )
        self.match_port = transport.get_extra_info("sockname")[1]
        return [lobby_server, match_server]


def start_game(binaries_folder, login_port, extra_arguments, log_path=None):
    """Starts the test copy's game, signed in silently against the local server; its log into log_path if given."""
    log_file = open(log_path, "wb") if log_path else None  # the game keeps it open; closed when this process ends
    return subprocess.Popen(
        [
            os.path.join(binaries_folder, "survarium.exe"),
            f"-server={LOCAL_ADDRESS}:{login_port}",
            f"-product_name={PROFILE_NAME}",
            f"-account_name={PLAYER_NAME}",
            f"-account_password={PLAYER_NAME}",
            "-silent_login_client=1",
            f"-force_match_time_in_sec={UNLIMITED_MATCH_SECONDS}",
            *(["-log_to_stdout"] if log_file else []),
            *extra_arguments,
        ],
        cwd=binaries_folder,
        stdin=subprocess.DEVNULL,  # never our input: a read waiting on it would stall the game's start (Windows)
        stdout=log_file,
    )


def start_stub_game(login_port, stay_seconds, version, log_path):
    """Starts the tests' fake game (this script with --stub-game) instead of survarium.exe."""
    command = [
        sys.executable,
        "-I",
        os.path.abspath(__file__),
        "--stub-game",
        f"{LOCAL_ADDRESS}:{login_port}",
        "--stay",
        str(stay_seconds),
        "--version",
        version,
        "--game-log",
        log_path or "",
    ]
    return subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL)


def map_entry(install_folder, project):
    """Returns (game mode, map name) that starts the project: its play test mode, else its own mode."""
    resindex.CACHE = os.path.join(install_folder, "bake")
    index = resindex.Index(os.path.join(install_folder, "game"), "playtest")
    joined = project.replace("/", "_")
    found = (None, None)
    for descriptor, resolved, named, root in playmodes.map_modes(index.read):
        if descriptor == playmodes.PLAY_MODE_PREFIX + joined:
            return descriptor, named
        if resolved == project and (found[0] is None or descriptor == joined):
            found = (descriptor, named)
    return found


def read_map_checksum(checksums_path, map_name):
    """Returns the map's collision checksum from the bake's checksum table."""
    if not os.path.exists(checksums_path):
        raise BakeError(f"{checksums_path}: no checksum table", checksums_path, "Bake the map first")
    with open(checksums_path) as checksums_file:
        table = json.load(checksums_file)
    if map_name not in table:
        raise BakeError(f"{map_name}: not in the checksum table", checksums_path, "Save and bake this map first")
    return int(table[map_name], 16)


def test_copy_setup(arguments, install_folder, stages):
    """Reads the test copy: (its binaries folder, the game's extra arguments, the servers, a line describing them)."""
    map_name = arguments.map.replace("/", "_")
    binaries_069 = os.path.join(install_folder, "game", "binaries", "x64")
    binaries_047 = os.path.join(install_folder, "game", "binaries", "x86")
    ports = (arguments.login_port, arguments.lobby_port, arguments.match_port)
    if os.path.exists(os.path.join(binaries_069, "survarium.exe")):
        descriptor, project = map_entry(install_folder, arguments.map)
        if descriptor is None:
            raise BakeError(
                f"{arguments.map}: no game mode in the test copy names this map, so the game cannot start it",
                "",
                "Bake the map again, or give it a game mode",
            )
        playtest = Playtest(descriptor, 0, *ports, project, stages)
        description = f"local server on {LOCAL_ADDRESS} for {arguments.map} (map {descriptor}), played as a local match"
        return binaries_069, big_map_arguments(arguments.language), playtest, description
    if os.path.exists(os.path.join(binaries_047, "survarium.exe")):
        checksums_path = arguments.checksums or os.path.join(install_folder, "bake", "checksums_047.json")
        map_checksum = read_map_checksum(checksums_path, map_name)
        playtest = Playtest(map_name, map_checksum, *ports, None, stages)
        description = f"local server on {LOCAL_ADDRESS} for {map_name}, collision checksum {map_checksum:x}"
        return binaries_047, [], playtest, description
    raise BakeError(f"{install_folder}: no game in this test copy", "", "Bake the map first")


def big_map_arguments(language):
    """The 0.69 game's arguments: the language, and memory for big maps."""
    # The game's defaults stopped a 2.5 km map with 43 000 models at load. Geometry pool 1024 / 128 MB is the most its
    # buffer lists hold (128 buffers of 8 MB / 1 MB); 600 / 120 ran out on a big town with three detail levels per
    # model.
    return [
        f"-localization={language}",
        "-rh_allocator=512",
        "-render_allocator=64",
        "-min_unmanaged_arena_size=1024",
        "-max_resources_size=4096",
        "-vertex_memory=1024",
        "-index_memory=128",
        "-physics_allocator=4096",
        "-max_video_memory=8192",
        "-assume_video_memory_size=8192",
    ]


async def run(arguments, stages, stop):
    """Runs one play test until the game is closed or `stop` is set; returns the exit code (BakeError on a failure)."""
    install_folder = os.path.abspath(arguments.install)
    if not os.path.exists(os.path.join(install_folder, MARKER)):
        raise BakeError(f"{install_folder}: not a test copy made by Bake ({MARKER} is missing)", "", "Bake first")
    binaries_folder, extra_arguments, playtest, description = test_copy_setup(arguments, install_folder, stages)
    try:
        packet_servers = await playtest.serve()
    except OSError as error:
        raise BakeError(
            f"cannot open the local server ports: {error}", "", "Close the other play test or local server, then play"
        ) from error
    stages.reach("server listening")
    print_line(description)
    log_path = os.path.join(install_folder, GAME_LOG_NAME) if playtest.project else None
    game_log = GameLog(log_path) if log_path else None
    if arguments.fake_game is not None:
        game = start_stub_game(playtest.login_port, arguments.fake_game, "069" if playtest.project else "047", log_path)
    else:
        game = start_game(binaries_folder, playtest.login_port, extra_arguments, log_path)
    stages.reach("game started")
    print_line("the game is starting")
    while game.poll() is None and not stop.is_set():
        await asyncio.sleep(TICK_SECONDS)
        for packet_server in packet_servers:
            packet_server.tick()
        if game_log and not stages.reached("in the match") and game_log.level_loaded():
            stages.reach("in the match")
    return end_play_test(game, stages, stop, "loading the map" if playtest.project else "in the match")


def end_play_test(game, stages, stop, needed):
    """Ends the game the play test started (only it, by its process handle) when stopped; returns the exit code."""
    # `needed`: the stage a game closed by the player must have reached, else the play test failed.
    if game.poll() is None:
        game.terminate()
        game.wait(GAME_END_SECONDS)
    reached = stages.reached(needed)
    stages.reach("game closed")
    if stop.is_set():
        print_line("play test stopped: the game was ended")
        stages.progress.cancelled()
        return EXIT_CANCELLED
    if not reached:
        raise BakeError(
            f"the game closed before it reached '{needed}' (exit code {game.returncode})",
            GAME_LOG_NAME,
            "Read the test copy's game log, and bake again if the map changed since",
        )
    print_line("the game was closed: play test ended")
    return 0


async def stub_login(host, port):
    """Signs in like the game: returns the lobby port the login server names."""
    reader, writer = await asyncio.open_connection(host, port)

    async def receive():
        """Reads one login message."""
        size = (await reader.readexactly(1))[0]
        if size == 0:
            size = struct.unpack("<I", await reader.readexactly(4))[0]
        return await reader.readexactly(size)

    writer.write(bytes([1, LOGIN_SIGN_IN]))
    await receive()  # the key request
    writer.write(bytes([1, LOGIN_PASSWORD]))
    success = await receive()
    writer.close()
    return struct.unpack_from("<H", success, 10)[0]  # after type, result, account and address


def stub_peer(client, address, numbering, fixed_sizes):
    """A connection of the fake game's UDP socket to a server."""
    peer = Peer(address, client.transport, numbering, fixed_sizes)
    client.peers[address] = peer
    return peer


async def stub_receive(client, inbox, wanted):
    """Waits for a message of the type `wanted` (ticking the connections meanwhile); returns its payload."""
    deadline = time.monotonic() + STUB_TIMEOUT_SECONDS
    while time.monotonic() < deadline:
        try:
            received, payload = await asyncio.wait_for(inbox.get(), TICK_SECONDS)
        except asyncio.TimeoutError:
            client.tick()
            continue
        if received == wanted:
            return payload
    raise TimeoutError(f"the fake game got no message {wanted:#x}")


async def stub_game(login_address, stay_seconds, version, log_path):
    """The tests' fake game: signs in, walks the lobby and (0.47) the match as the game does, or (0.69) writes the game
    log's level-loaded line; stays `stay_seconds`, then quits. Returns the exit code."""
    host, port = login_address.rsplit(":", 1)
    lobby_port = await stub_login(host, int(port))
    numbering = lobby_message_numbering_069 if version == "069" else lobby_message_numbering
    inbox = asyncio.Queue()
    client = PacketServer(lambda peer, kind, payload: inbox.put_nowait((kind, payload)), numbering, {})
    await asyncio.get_running_loop().create_datagram_endpoint(lambda: client, local_addr=(LOCAL_ADDRESS, 0))
    lobby = stub_peer(client, (host, lobby_port), numbering, {})
    lobby.send(LOBBY_SIGN_IN, b"")
    if version == "069":
        await stub_receive(client, inbox, LOBBY_REQUEST_SUCCEEDED)
        with open(log_path, "ab") as log_file:
            log_file.write(b"game <info>\t[00:00:00.000]\t" + GAME_LOG_LEVEL_LOADED + b" 00000000\n")
    else:
        address = await stub_receive(client, inbox, LOBBY_MATCH_ADDRESS)
        match_port = struct.unpack_from("<H", address, 1 + address[0])[0]
        match = stub_peer(client, (host, match_port), MATCH_MESSAGE_NUMBERING.get, MATCH_FIXED_SIZES)
        exchanges = ((MATCH_HELLO, MATCH_PORT_RANGE), (MATCH_JOIN, MATCH_OPTIONS), (MATCH_LEVEL_LOADED, MATCH_WORLD))
        for request, reply in exchanges:
            match.send(request, bytes(MATCH_FIXED_SIZES[request]))
            await stub_receive(client, inbox, reply)
    deadline = time.monotonic() + stay_seconds
    while time.monotonic() < deadline:
        await asyncio.sleep(TICK_SECONDS)
        client.tick()
    client.transport.close()
    return 0


def main():
    """Reads the arguments and runs the play test (or, with --stub-game, the tests' fake game)."""
    parser = argparse.ArgumentParser()
    parser.add_argument("--install")
    parser.add_argument("--map")
    parser.add_argument("--checksums")
    parser.add_argument("--login-port", type=int, default=65000)
    parser.add_argument("--lobby-port", type=int, default=65011)
    parser.add_argument("--match-port", type=int, default=65012)
    parser.add_argument("--language", default="english")
    parser.add_argument("--stdin-control", action="store_true", help='a line "stop" on standard input ends the game')
    parser.add_argument("--fake-game", type=float, metavar="SECONDS", help="tests: a fake game that stays SECONDS")
    parser.add_argument("--stub-game", metavar="HOST:PORT", help=argparse.SUPPRESS)  # the fake game itself
    parser.add_argument("--stay", type=float, default=1, help=argparse.SUPPRESS)
    parser.add_argument("--version", default="047", help=argparse.SUPPRESS)
    parser.add_argument("--game-log", default="", help=argparse.SUPPRESS)
    arguments = parser.parse_args()
    if arguments.stub_game:
        sys.exit(asyncio.run(stub_game(arguments.stub_game, arguments.stay, arguments.version, arguments.game_log)))
    if not arguments.install or not arguments.map:
        parser.error("--install and --map are needed")
    stages = Stages()
    stop = cancel_from_stdin(("stop", "cancel")) if arguments.stdin_control else threading.Event()
    try:
        code = asyncio.run(run(arguments, stages, stop))
    except BakeError as error:
        stages.progress.failed(error.message, error.file, error.fix)
        sys.exit(error.message)
    sys.exit(code)


if __name__ == "__main__":
    main()
