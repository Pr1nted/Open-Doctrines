Gearbox 1.7 opens the military's money and the air force to mods, under the
existing **Military.Read** and **Military.Write** capabilities. Twelve imports,
all additive.

**Reading** (`Military.Read`):

- `country_military_budget`: what share of a branch's bill a country pays,
  500 to 1500 per mille, for the army, the navy and the air force.
- `country_military_bill`: what that branch strictly needs a turn.
- `ship_wear`: the turns a hull has run without full maintenance.
- `province_air_structure` (none, airfield or AA site), `province_air_level`
  and `province_air_damage`.
- `province_aircraft` and `country_aircraft`.

**Acting** (`Military.Write`):

- `set_country_military_budget`
- `build_air_structure`
- `order_aircraft`
- `order_air_mission`

No capability was added, and nothing was renamed, removed or re-signed, so
every 1.6 mod keeps working.
