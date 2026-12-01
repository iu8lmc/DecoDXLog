#!/usr/bin/env python3
"""Read-only PREDICT snapshot adapter through the DecoDXLog local API."""
import argparse
from datetime import datetime, timezone
import json
import math
import os
import re
import sys
import urllib.error

from recent_activity import fetch_json


def utc_now():
    return datetime.now(timezone.utc)


def read_tracker(port, token, expected_tle=None):
    if not 1 <= port <= 65535 or not token or not token.isascii() or any(c in token for c in "\r\n"):
        raise ValueError("invalid port or read-only token")
    if expected_tle is not None and not re.fullmatch(r"[0-9a-f]{64}", expected_tle):
        raise ValueError("invalid expected TLE fingerprint")
    caps = fetch_json(port, "/api/v1/capabilities?apiVersion=1", token)
    operations = caps.get("operations")
    if (type(caps.get("apiVersion")) is not int or caps.get("apiVersion") != 1 or (caps.get("permissionModel") not in ("read-only-token", "extension-token")
                or (caps.get("permissionModel") == "extension-token" and caps.get("perExtensionPermissions") is not True))
            or not isinstance(operations, list) or "tracker.read" not in operations or any(not isinstance(operation, str) for operation in operations)
            or not set(operations).issubset({"qso.read", "status.read", "worked.read", "tracker.read"})):
        raise ValueError("compatible read-only tracker access is required")
    state = fetch_json(port, "/api/v1/tracker", token)
    if state.get("source") != "predict_udp" or any(type(state.get(k)) is not bool for k in ("available", "fresh", "orbitalFresh", "busy")):
        raise ValueError("unsupported tracker status")
    if state["available"]:
        if not isinstance(state.get("satellite"), str) or not state["satellite"]:
            raise ValueError("missing satellite identity")
        for key in ("azimuth", "elevation", "doppler100MHz"):
            if type(state.get(key)) not in (int, float) or not math.isfinite(state[key]):
                raise ValueError("invalid tracker value")
        if not 0 <= state["azimuth"] <= 360 or not -90 <= state["elevation"] <= 90:
            raise ValueError("invalid tracker position")
        times = []
        for key in ("receivedAt", "tleEpoch"):
            value = state.get(key)
            if not isinstance(value, str) or not value.endswith("Z"):
                raise ValueError("invalid UTC tracker time")
            try:
                parsed = datetime.fromisoformat(value[:-1] + "+00:00")
            except ValueError as exc:
                raise ValueError("invalid UTC tracker time") from exc
            if parsed.tzinfo is None or parsed.utcoffset() != timezone.utc.utcoffset(parsed):
                raise ValueError("invalid UTC tracker time")
            times.append(parsed)
        now = utc_now()
        received_age = (now - times[0]).total_seconds()
        orbital_age = (now - times[1]).total_seconds()
        locally_fresh = 0 <= received_age <= 10 and 0 <= orbital_age <= 14 * 86400
    else:
        locally_fresh = False
    usable = state["available"] and state["fresh"] and state["orbitalFresh"] and not state["busy"] and locally_fresh
    match = None if expected_tle is None else state.get("tleFingerprint") == expected_tle
    return {"scope": "tracker_snapshot", "freshForReview": usable and match is not False,
            "tleMatchesExpected": match, "control": "none", "snapshot": state}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, required=True)
    parser.add_argument("--expect-tle", help="expected lowercase SHA-256 fingerprint for the reviewed pass")
    args = parser.parse_args()
    try:
        result = read_tracker(args.port, os.environ.get("DECODXLOG_READ_TOKEN", ""), args.expect_tle)
    except (ValueError, OSError, urllib.error.URLError) as exc:
        print(f"Tracker unavailable: {type(exc).__name__}", file=sys.stderr)
        return 1
    print(json.dumps(result, ensure_ascii=False, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
