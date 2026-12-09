#!/usr/bin/env python3
"""Build ISO 3166 alpha-3 to alpha-2 mapping by querying Wikipedia API."""

import json
import sys
import urllib.request
import urllib.parse

def _skip_ws(s, i):
    while i < len(s) and s[i].isspace():
        i += 1
    return i


def _iso3166code(text):
    """The two-letter code in '"pageprops": {... "iso3166code": "XX"', or None.

    Searches "pageprops" objects in order; inside one it takes the last
    "iso3166code" key before the object's first closing brace.
    """
    start = text.find('"pageprops"')
    while start != -1:
        i = _skip_ws(text, start + len('"pageprops"'))
        if text.startswith(":", i):
            i = _skip_ws(text, i + 1)
            if text.startswith("{", i):
                close = text.find("}", i + 1)
                region = text[i + 1:] if close == -1 else text[i + 1:close]
                k = region.rfind('"iso3166code"')
                while k != -1:
                    j = _skip_ws(region, k + len('"iso3166code"'))
                    if region.startswith(":", j):
                        j = _skip_ws(region, j + 1)
                        code = region[j + 1:j + 3]
                        if (region.startswith('"', j) and region.startswith('"', j + 3)
                                and len(code) == 2
                                and all("A" <= c <= "Z" for c in code)):
                            return code
                    k = region.rfind('"iso3166code"', 0, k)
        start = text.find('"pageprops"', start + 1)
    return None


COUNTRIES_JSON = sys.argv[1] if len(sys.argv) > 1 else "data/countries.json"

with open(COUNTRIES_JSON) as f:
    data = json.load(f)

isos = set()
for v in data.values():
    iso = v.get("iso_a3", "")
    if iso and iso != "-99":
        isos.add(iso)

# Try to get alpha-2 from Wikipedia API for each
# Wikipedia stores ISO 3166-1 alpha-2 in infobox
mapping = {}

for iso3 in sorted(isos):
    params = {
        "action": "query",
        "prop": "pageprops",
        "titles": iso3,
        "format": "json"
    }
    url = "https://en.wikipedia.org/w/api.php?" + urllib.parse.urlencode(params)
    req = urllib.request.Request(url, headers={"User-Agent": "OpenDoctrines/1.0"})
    try:
        resp = urllib.request.urlopen(req, timeout=5)
        text = resp.read().decode()
        # Parse the response
        code = _iso3166code(text)
        if code:
            mapping[iso3] = code.lower()
        else:
            mapping[iso3] = None
    except:
        mapping[iso3] = None

# Print as Python dict
print("ISO_MAP = {")
for iso3, iso2 in sorted(mapping.items()):
    print(f'    "{iso3}": {json.dumps(iso2)}', end="")
    print(",")
print("}")
