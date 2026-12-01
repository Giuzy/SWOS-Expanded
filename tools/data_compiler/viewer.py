#!/usr/bin/env python3
"""Menu connection of compiled competitions (VIEW COMPETITIONS / region buttons).

The game's menus read the CE definitions themselves; a competition appears
in them through three data fields (no menu code per competition):
  * viewer_button        club competitions: listed on the manager's club
                         screen when the club is an entrant (ExpCeViewer_ClubButtons)
  * viewer_native_comp_id the OG native cup row the CE page replaces
  * viewer_region (80..85) + viewer_region_slot (0..1): national-team
                         competitions, one of two buttons on the OG selector
                         screen of that region (ExpCeViewer_RegionButton)
Everything else (calendar, tables, brackets, ranking, CAREER, DEBUG WORLD)
reads the same CE ledger and needs no per-competition connection.

This module DERIVES the fields from the packet identity, never invents a
layout: the OG screens are not changed. If the 2 slots of a region are taken,
the competition is NOT CONNECTED (a layout change needs the owner's approval).
A `viewer` field in the packet (reviewed) always wins over the derivation.
"""
REGION_OF = {'UEFA': 80, 'CAF': 81, 'CONMEBOL': 82, 'CONCACAF': 83, 'AFC': 84, 'OFC': 85}
CLUB_CATEGORIES = ('NATIONAL_CUP', 'SUPER_CUP', 'CONTINENTAL_CLUB', 'INTERCONTINENTAL_CLUB', 'PLAYOFF',
                   'LEAGUE_CUP', 'SUPERCUP_OR_INTERCONTINENTAL')
NATIONAL_TEAM = ('NATIONAL_TEAM', 'NATIONAL_TEAM_TOURNAMENT', 'NATIONAL_TEAM_QUALIFIER_GROUP')


def derive(defn, category, confederation):
    """Fields to add to the definition (only those it does not already declare).
    Returns (fields, region_needed|None, note)."""
    if any(k in defn for k in ('viewer_button', 'viewer_region')):
        return {}, None, 'declared'
    if category in CLUB_CATEGORIES:
        return {'viewer_button': True}, None, 'club button'
    if category in NATIONAL_TEAM:
        r = REGION_OF.get(confederation)
        if r:
            return {'viewer_region': r}, r, 'region %d button' % r
        return {'viewer_button': True}, None, 'no region for confederation ' + str(confederation)
    return {}, None, 'no viewer entry for category ' + str(category)


def free_slot(competitions, region, family_id=None):
    """First free slot (0/1) of a region. A definition of the same family (a
    competition continuing as a new definition) may share its own slot."""
    taken = {}
    for c in competitions:
        if c.get('viewer_region') == region:
            taken[c.get('viewer_region_slot', 0)] = c.get('family', c.get('id'))
    if family_id is not None:
        for slot, fam in taken.items():
            if fam == family_id:
                return slot
    for slot in (0, 1):
        if slot not in taken:
            return slot
    return None


def selftest():
    f, need, _ = derive({'id': 1}, 'NATIONAL_CUP', 'NATIONAL')
    assert f == {'viewer_button': True} and need is None
    f, need, _ = derive({'id': 2}, 'NATIONAL_TEAM', 'UEFA')
    assert f == {'viewer_region': 80} and need == 80
    assert derive({'viewer_button': False}, 'NATIONAL_CUP', 'NATIONAL')[0] == {}
    comps = [{'id': 7, 'viewer_region': 80, 'viewer_region_slot': 0}]
    assert free_slot(comps, 80) == 1 and free_slot(comps, 81) == 0
    comps.append({'id': 8, 'viewer_region': 80, 'viewer_region_slot': 1})
    assert free_slot(comps, 80) is None and free_slot(comps, 80, family_id=7) == 0
    print('PASS viewer derivation / region slots / family share / full region NOT CONNECTED')


if __name__ == '__main__':
    selftest()
