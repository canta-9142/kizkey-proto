#!/usr/bin/env python3
"""Local, request-scoped conversion and completion experiment."""
import argparse
import json
import socket
import struct
import sys
from dataclasses import dataclass
from pathlib import Path

MAX_FRAME = 1_048_576


@dataclass(frozen=True)
class Profile:
    name: str
    description: str
    path_contains: tuple[str, ...]
    terms: tuple[str, ...]
    phrases: tuple[str, ...]


def load_profiles(path):
    profiles = json.loads(Path(path).read_text(encoding="utf-8"))
    return tuple(Profile(p["name"], p["description"],
                         tuple(p["path_contains"]), tuple(p["terms"]),
                         tuple(p["phrases"])) for p in profiles)


def select_profile(path, profiles):
    # Only explicitly configured document paths activate a profile.
    # A request is a fresh snapshot, not inherited from previous requests.
    parts = Path(path).parts
    return next((p for p in profiles if any(
        marker in parts for marker in p.path_contains)), None)


def receive_exact(connection, size):
    data = bytearray()
    while len(data) < size:
        chunk = connection.recv(size - len(data))
        if not chunk:
            raise EOFError("backend closed connection before full response")
        data.extend(chunk)
    return bytes(data)


def azookey_request(socket_path, request, timeout=0.5):
    """azookeyd's documented little-endian length-prefixed JSON protocol."""
    payload = json.dumps(request, ensure_ascii=False).encode("utf-8")
    if len(payload) > MAX_FRAME:
        raise ValueError("request too large")
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as conn:
        conn.settimeout(timeout)
        conn.connect(socket_path)
        conn.sendall(struct.pack("<I", len(payload)) + payload)
        size, = struct.unpack("<I", receive_exact(conn, 4))
        if size > MAX_FRAME:
            raise ValueError("response too large")
        result = json.loads(receive_exact(conn, size).decode("utf-8"))
    if not isinstance(result, dict) or not isinstance(result.get("candidates"), list):
        raise ValueError("invalid backend response")
    return result["candidates"]


def completions(prefix, profile):
    """Append-only proposals from the active profile; no implicit commit."""
    if not prefix or profile is None:
        return []
    offers = []
    for phrase in dict.fromkeys((*profile.terms, *profile.phrases)):
        # Match the suffix of the recently typed text with a phrase prefix.
        for n in range(min(len(prefix), len(phrase) - 1), 0, -1):
            if prefix.endswith(phrase[:n]):
                # Avoid low-confidence one-character predictions.
                if n >= 2:
                    offers.append((n, phrase[n:], phrase))
                break
    offers.sort(key=lambda item: (-item[0], len(item[1]), item[2]))
    seen = set()
    result = []
    for matched, suffix, phrase in offers:
        if suffix not in seen:
            seen.add(suffix)
            result.append({"append": suffix, "match_chars": matched, "phrase": phrase})
    return result[:5]


def handle(request, profiles, backend, model=None):
    if not isinstance(request, dict):
        raise ValueError("request must be an object")
    action = request.get("action")
    if action not in ("convert", "complete"):
        raise ValueError("action must be convert or complete")
    revision = request.get("revision")
    # The frontend must mark sensitive fields before forwarding anything.
    # No backend calls or completion on explicitly sensitive requests.
    if request.get("sensitive", False):
        return {"revision": revision, "status": "suppressed"}
    if not isinstance(request.get("path", ""), str):
        raise ValueError("path must be a string")
    baseline = request.get("baseline", False)
    profile = None if baseline else select_profile(request.get("path", ""), profiles)
    result = {"revision": revision, "profile": profile.name if profile else None}
    if action == "complete":
        prefix = request.get("prefix", "")
        if not isinstance(prefix, str):
            raise ValueError("prefix must be a string")
        return {**result, "status": "ok", "suggestions": completions(prefix, profile)}
    reading = request.get("reading", "")
    if not isinstance(reading, str) or not reading or len(reading) > 256:
        raise ValueError("reading must be a non-empty string of at most 256 characters")
    left = request.get("left_context", "")
    if not isinstance(left, str):
        raise ValueError("left_context must be a string")
    payload = {"input": reading}
    if profile:
        payload["context"] = left[-256:]
    if model:
        payload["zenzai"] = {"weight": model, "version": 3, "inferenceLimit": 1}
        if profile:
            payload["zenzai"]["profile"] = profile.description
    try:
        candidates = backend(payload)
    except (OSError, EOFError, ValueError, TypeError):
        # Don't leak input in exception messages or fabricate conversions.
        # A future frontend keeps its existing IME path on this status.
        return {**result, "status": "backend_unavailable", "candidates": []}
    return {**result, "status": "ok", "candidates": candidates}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profiles", required=True)
    parser.add_argument("--socket", help="explicit path to a local azookeyd socket")
    parser.add_argument("--model", help="absolute path to a Zenzai GGUF model")
    parser.add_argument("--timeout", type=float, default=0.5)
    args = parser.parse_args()
    if args.timeout <= 0:
        parser.error("--timeout must be positive")
    profiles = load_profiles(args.profiles)

    def backend(payload):
        if not args.socket:
            raise OSError("no backend configured")
        return azookey_request(args.socket, payload, args.timeout)

    for line in sys.stdin:
        try:
            result = handle(json.loads(line), profiles, backend, args.model)
        except (ValueError, TypeError):
            result = {"status": "invalid_request"}
        print(json.dumps(result, ensure_ascii=False), flush=True)


if __name__ == "__main__":
    main()
