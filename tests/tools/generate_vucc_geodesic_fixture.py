#!/usr/bin/env python3
"""Regenerate VUCC near-limit WGS84 samples (requires geographiclib 2.x)."""
import json
import pathlib
import random
from geographiclib.geodesic import Geodesic

rng = random.Random(28112026)
out = []
# Diverse latitudes include the poles and the longitude wrap. Points are
# strictly within the official pairwise limits; locators are areas, not points.
starts = [(0, 0), (48.1, 10.2), (89.8, 179.9), (-89.8, -179.9), (10, 179.999), (-35, -179.999)]

def grid(lat, lon, length):
    x, y = lon + 180, lat + 90
    parts = [chr(65 + int(x // 20)), chr(65 + int(y // 10))]
    x %= 20; y %= 10
    parts += [str(int(x // 2)), str(int(y))]
    x %= 2; y %= 1
    if length >= 6:
        parts += [chr(65 + int(x * 12)), chr(65 + int(y * 24))]
        x %= 1 / 12; y %= 1 / 24
    if length >= 8:
        parts += [str(min(9, int(x * 120))), str(min(9, int(y * 240)))]
    return ''.join(parts)

for length in (4, 6, 8):
    for limit_km in (200.0, 0.3):
        for lat, lon in starts:
            for _ in range(4):
                for outside in (False, True):
                    direction = rng.uniform(0, 360)
                    # Outside samples are far enough apart even for coarse cells.
                    distance = 2_000_000 if outside else limit_km * 1000 - 0.05
                    point = Geodesic.WGS84.Direct(lat, lon, direction, distance)
                    lat2, lon2 = point['lat2'], point['lon2']
                    actual = Geodesic.WGS84.Inverse(lat, lon, lat2, lon2)['s12']
                    assert (actual > limit_km * 1000) == outside
                    out.append(dict(a=grid(lat, lon, length), b=grid(lat2, lon2, length),
                        lat1=lat, lon1=lon, lat2=lat2, lon2=lon2, limitKm=limit_km,
                        referenceMetres=actual, outside=outside))
path = pathlib.Path(__file__).resolve().parents[1] / 'data' / 'vucc_wgs84_distance_cases.json'
path.write_text(json.dumps(out, indent=2) + '\n', encoding='utf-8')
print(f'{len(out)} independent WGS84 cases saved to {path}')
