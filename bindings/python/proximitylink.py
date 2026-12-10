"""Thin ctypes binding for ProximityLink ABI 2 lifecycle and ordered GATT adapters."""
from __future__ import annotations

import ctypes as c
from pathlib import Path
import uuid

OK, INVALID, UNSUPPORTED, POLICY, BACKPRESSURE, QUOTA, DISCONNECTED = range(7)
EMPTY = 13
ABI = 2


class Error(RuntimeError):
    def __init__(self, operation: str, status: int):
        super().__init__(f"{operation} failed ({status})")
        self.status = status


class UUID(c.Structure):
    _fields_ = [("bytes", c.c_uint8 * 16)]

    @classmethod
    def from_text(cls, value: str) -> UUID:
        return cls((c.c_uint8 * 16).from_buffer_copy(uuid.UUID(value).bytes))


class Fingerprint(c.Structure):
    _fields_ = [("bytes", c.c_uint8 * 32)]


class PeerInfo(c.Structure):
    _fields_ = [("handle", c.c_uint64), ("fingerprint", Fingerprint), ("verified", c.c_uint32)]


class TransferInfo(c.Structure):
    _fields_ = [("size", c.c_uint32), ("abi_version", c.c_uint32), ("inbound", c.c_uint32),
                ("state", c.c_uint32), ("kind", c.c_uint32), ("result", c.c_int32),
                ("bytes", c.c_uint64), ("total", c.c_uint64), ("peer", Fingerprint), ("id", UUID),
                ("sha256", c.c_uint8 * 32), ("content_type", c.c_char * 129),
                ("display_name", c.c_char * 256), ("schema", c.c_char * 129),
                ("schema_version", c.c_uint32)]


class Config(c.Structure):
    _fields_ = [("size", c.c_uint32), ("abi_version", c.c_uint32), ("simulator", c.c_void_p),
                ("storage_directory", c.c_char_p), ("identity_seed", c.POINTER(c.c_uint8))]


class ServiceConfig(c.Structure):
    _fields_ = [("size", c.c_uint32), ("abi_version", c.c_uint32), ("id", UUID),
                ("major", c.c_uint16), ("schema_count", c.c_uint16), ("schemas", c.c_void_p),
                ("quota", c.c_uint64), ("flags", c.c_uint32)]


class LinkConfig(c.Structure):
    _fields_ = [("size", c.c_uint32), ("abi_version", c.c_uint32), ("initiator", c.c_uint32),
                ("max_transmit", c.c_uint32), ("max_receive", c.c_uint32)]


class SDK:
    def __init__(self, library: str | Path):
        self.lib = c.CDLL(str(Path(library).resolve()))
        ptr, u32, u64 = c.c_void_p, c.c_uint32, c.c_uint64
        p32, p64, byte_p = c.POINTER(u32), c.POINTER(u64), c.POINTER(c.c_uint8)
        self._bind("pl_abi_version", u32)
        if self.lib.pl_abi_version() != ABI:
            raise RuntimeError("Unsupported ProximityLink ABI")
        entries = {
            "create": (c.POINTER(Config), c.POINTER(ptr)),
            "use_host_transport": (ptr,),
            "start": (ptr,),
            "stop": (ptr,),
            "register_service": (ptr, c.POINTER(ServiceConfig), c.POINTER(ptr)),
            "set_discoverable": (ptr, u32),
            "list_peers": (ptr, c.POINTER(PeerInfo), u32, p32),
            "send_text": (ptr, u64, byte_p, u64, c.POINTER(UUID)),
            "get_transfer": (ptr, c.POINTER(Fingerprint), c.POINTER(UUID), u32,
                             c.POINTER(TransferInfo)),
            "transport_attach": (ptr, c.POINTER(LinkConfig), p64),
            "transport_detach": (ptr, u64),
            "transport_feed": (ptr, u64, byte_p, u32),
            "transport_peek": (ptr, u64, byte_p, u32, p32),
            "transport_commit": (ptr, u64, u32),
            "transport_step": (ptr, u32),
        }
        for name, args in entries.items():
            self._bind("pl_" + name, c.c_int32, *args)
        self._bind("pl_destroy", None, ptr)

    def _bind(self, name: str, result, *args) -> None:
        fn = getattr(self.lib, name)
        fn.restype = result
        fn.argtypes = args

    def call(self, name: str, *args, allowed=()) -> int:
        status = getattr(self.lib, "pl_" + name)(*args)
        if status != OK and status not in allowed:
            raise Error(name, status)
        return status


class Host:
    """One explicitly started runtime. Use on a single thread/executor."""

    def __init__(self, sdk: SDK, application: str):
        self.sdk = sdk
        self.runtime = c.c_void_p()
        self.service = c.c_void_p()
        config = Config(c.sizeof(Config), ABI, None, None, None)
        sdk.call("create", c.byref(config), c.byref(self.runtime))
        try:
            sdk.call("use_host_transport", self.runtime)
            service = ServiceConfig(c.sizeof(ServiceConfig), ABI, UUID.from_text(application),
                                    1, 0, None, 0, 1)
            sdk.call("register_service", self.runtime, c.byref(service), c.byref(self.service))
            sdk.call("set_discoverable", self.service, 1)
            sdk.call("start", self.runtime)
        except BaseException:
            self.close()
            raise

    def __enter__(self) -> Host:
        return self

    def __exit__(self, *_):
        self.close()

    def close(self) -> None:
        if self.runtime:
            self.sdk.lib.pl_destroy(self.runtime)
            self.runtime = c.c_void_p()
            self.service = c.c_void_p()

    def attach(self, initiator: bool, transmit: int = 20, receive: int = 20) -> Link:
        key = c.c_uint64()
        config = LinkConfig(c.sizeof(LinkConfig), ABI, initiator, transmit, receive)
        self.sdk.call("transport_attach", self.runtime, c.byref(config), c.byref(key))
        return Link(self, key.value)

    def peers(self) -> list[PeerInfo]:
        count = c.c_uint32()
        self.sdk.call("list_peers", self.service, None, 0, c.byref(count))
        peers = (PeerInfo * count.value)()
        self.sdk.call("list_peers", self.service, peers, len(peers), c.byref(count))
        if count.value>len(peers):
            raise RuntimeError("Peer list changed outside the serialized host executor")
        return list(peers[:count.value])

    def send_text(self, peer: PeerInfo, text: str) -> UUID:
        payload = text.encode()
        data = (c.c_uint8 * len(payload)).from_buffer_copy(payload)
        transfer = UUID()
        self.sdk.call("send_text", self.service, peer.handle, data, len(payload), c.byref(transfer))
        return transfer

    def transfer(self, peer: PeerInfo, transfer: UUID) -> TransferInfo:
        result = TransferInfo()
        result.size = c.sizeof(TransferInfo)
        result.abi_version = ABI
        self.sdk.call("get_transfer", self.service, c.byref(peer.fingerprint), c.byref(transfer),
                      0, c.byref(result))
        return result

    def step(self, elapsed_ms: int) -> None:
        self.sdk.call("transport_step", self.runtime, elapsed_ms)


class Link:
    def __init__(self, host: Host, key: int):
        self.host = host
        self.key = key

    def close(self) -> None:
        if self.key and self.host.runtime:
            self.host.sdk.call("transport_detach", self.host.runtime, self.key, allowed=(DISCONNECTED,))
        self.key = 0

    def feed(self, payload: bytes):
        if not payload:
            raise ValueError("empty GATT value")
        data = (c.c_uint8 * len(payload)).from_buffer_copy(payload)
        self.host.sdk.call("transport_feed", self.host.runtime, self.key, data, len(data))

    def peek(self) -> bytes:
        data = (c.c_uint8 * 512)()
        count = c.c_uint32()
        self.host.sdk.call("transport_peek", self.host.runtime, self.key, data, len(data),
                           c.byref(count), allowed=(EMPTY,))
        return bytes(data[:count.value])

    def commit(self, count: int):
        self.host.sdk.call("transport_commit", self.host.runtime, self.key, count)
