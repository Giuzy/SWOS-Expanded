"""The inserter asks, one question at a time, for whatever a competition still lacks, and writes the answers into the
country's approval file (docs/competition_research/approvals/2627/<CC>.json). evidence_publish then builds and gates.

Nothing is guessed: unconfirmed (P) data needs a yes, an ambiguous name needs a choice, a missing value is typed.
"0" stops at any question; every answer already given is saved and not asked again.
Same console, same menu: only lines of text.
"""
import json
import re
from datetime import date
from pathlib import Path

import candidate_registration
import club_drafts
import evidence_ce
import evidence_links
import evidence_publish
import native_clubs
from operator_ui import ask, heading, ui

POSITIONS = ('GK', 'RB', 'LB', 'D', 'RW', 'LW', 'M', 'FW')
DAYS = evidence_ce.DAYS
WHAT = {'participants': 'le squadre partecipanti', 'format': 'il formato (squadre e partite)',
        'roundDates': 'le date dei turni', 'competitionDays': 'i giorni di gara',
        'regulation': 'il regolamento (punti, panchina, sostituzioni)'}


class Stop(Exception):
    pass


def block(*lines):
    ui()
    for line in lines:
        ui(line)
    ui()


def answer(question, *context):
    block(*context, question, '(0 = FERMA: le risposte gia date restano salvate)')
    s = ask('RISPOSTA:')
    if s == '0':
        raise Stop
    return s


def yes(question, *context):
    while True:
        s = answer(question + '  S = SI, N = NO', *context).upper()
        if s in ('S', 'N'):
            return s == 'S'
        ui('SCRIVI S OPPURE N.')


def typed(question, parse, hint, *context):
    """Repeats until `parse` accepts the text (it returns None to refuse)."""
    while True:
        value = parse(answer(question, *context))
        if value is not None:
            return value
        ui('RISPOSTA NON VALIDA. ' + hint)


def number(lo, hi):
    return lambda s: int(s) if s.isdigit() and lo <= int(s) <= hi else None


def iso(s):
    m = re.fullmatch(r'\s*(\d{1,2})[/.-](\d{1,2})[/.-](\d{4})\s*', s)
    try:
        return (date(int(m[3]), int(m[2]), int(m[1])) if m else date.fromisoformat(s.strip())).isoformat()
    except ValueError:
        return None


def weekdays(s):
    names = dict(zip(('LUN', 'MAR', 'MER', 'GIO', 'VEN', 'SAB', 'DOM'), DAYS))
    out = [names.get(x, x) for x in s.upper().replace(',', ' ').split()]
    return out if out and all(x in DAYS for x in out) else None


def words(name):
    drop = {'FC', 'SC', 'CF', 'AC', 'CLUB', 'FOOTBALL', 'THE'}
    return set(native_clubs.ascii_upper(name, 60).replace('-', ' ').replace('.', ' ').split()) - drop


def match_name(name, candidates):
    """-> the single candidate with the same words, or None."""
    mine = words(name)
    hits = [c for c in candidates if words(c) == mine] or [c for c in candidates if mine and (mine <= words(c) or words(c) <= mine)]
    return hits[0] if len(hits) == 1 else None


def choose(title, name, candidates):
    """A name that does not match by itself: the user picks it from a list (N = none of these)."""
    mine = words(name)
    ordered = sorted(candidates, key=lambda c: (-len(mine & words(c)), c))
    rows = ['%3d. %s' % (i, c) for i, c in enumerate(ordered, 1)]

    def parse(s):
        if s.upper() == 'N':
            return ''
        return ordered[int(s) - 1] if s.isdigit() and 1 <= int(s) <= len(ordered) else None

    return typed('%s: quale voce corrisponde a %s?  NUMERO, oppure N = NESSUNA' % (title, name), parse,
                 'Scrivi il numero della riga oppure N.', *rows)


class Session:
    def __init__(self, country, root):
        self.country, self.root = country, Path(root)
        from copy import deepcopy
        self.expected_approval = deepcopy(evidence_publish.load_approval(country, self.root))
        self.doc = deepcopy(self.expected_approval) or {
            'schema': evidence_publish.SCHEMA, 'world': '2627', 'country': country,
            'approvedBy': 'answers given to the inserter', 'provisionalValues': False, 'competitions': {}}
        self.research = evidence_publish.Research(country, self.root)
        import wikipedia_seasons as wps
        self.country_name = wps.country_name(country) or country
        self.table = native_clubs.nationality_table()

    def save(self):
        from copy import deepcopy
        import country_operational
        self.research.assert_sources(self.root, self.country)
        country_operational.refresh(self.root, self.country, new_approval=self.doc,
                                    expected_approval=self.expected_approval)
        self.expected_approval = deepcopy(self.doc)

    # ------------------------------------------------------------ competition
    def linked(self, key, comp):
        resolved = evidence_links.resolve(self.country, self.research.audits, self.research.frozen_evidence['links'])
        out = [v for _, link, _, v in resolved if link['target'] == key]
        for path, value in (comp.get('set') or {}).items():
            node = leaf = {}
            parts = path.split('.')
            for part in parts[:-1]:
                node[part] = {}
                node = node[part]
            node[parts[-1]] = value
            out.append(leaf)
        return out

    def put(self, comp, path, value):
        comp.setdefault('set', {})[path] = value
        self.save()

    def confirm_unconfirmed(self, entry, comp):
        sections = list(entry.get('auditPayloads') or []) + self.linked(entry['key'], comp)
        show = {'format': ('format.teams', 'format.stage1.teams', 'format.regularStage.teams', 'format.meetings'),
                'roundDates': ('roundDates',), 'competitionDays': ('competitionDays', 'weekdays'),
                'participants': ('participants',), 'regulation': ('regulation',)}
        for field, what in WHAT.items():
            if entry['fields'].get(field) != 'P' or field in comp.setdefault('approved', []):
                continue
            value = evidence_ce._pick(sections, show[field])
            found = json.dumps(value, ensure_ascii=False)[:200] if value is not None else '(vedi la ricerca del paese)'
            if yes('Vuoi usare questo dato anche se non e confermato?',
                   entry['name'].upper() + ': ' + what + ' NON sono confermati.', 'Trovato: ' + found):
                comp['approved'].append(field)
                self.save()
            else:
                ui('Va bene: senza questo dato il campionato non verra inserito.')

    def missing_values(self, entry, comp):
        """Asks the values the CE conversion reports as absent, until none can be asked any more."""
        name = entry['name'].upper()
        asked = set()
        while True:
            sections = list(entry.get('auditPayloads') or []) + self.linked(entry['key'], comp)
            teams = evidence_ce._pick(sections, ('format.stage1.teams', 'format.regularStage.teams', 'format.teams', 'format.clubs'))
            fake = ['1:%d' % i for i in range(1, (teams if isinstance(teams, int) else 0) + 1)]
            _, missing = evidence_ce.convert(entry, fake, 1, self.linked(entry['key'], comp), tuple(comp.get('approved') or ()))
            todo = [m for m in missing if m not in asked and '(serve V' not in m and not m.startswith('participants:')]
            if not todo:
                return [m for m in missing if not m.startswith('participants:')]
            m = todo[0]
            asked.add(m)
            head = (name + ': MANCA UN DATO.', m)
            if 'numero di squadre' in m:
                self.put(comp, 'format.teams', typed('Quante squadre ci sono?', number(2, 64), 'Un numero da 2 a 64.', *head))
            elif 'numero di incontri' in m:
                self.put(comp, 'format.meetings', typed(
                    'Quante volte si incontrano due squadre? (2 = andata e ritorno)', number(1, 4), 'Da 1 a 4.', *head))
            elif 'prima partita' in m:
                self.put(comp, 'roundDates.firstMatch', typed('Data della prima partita? (GG/MM/AAAA)', iso, 'Esempio 05/09/2026.', *head))
            elif "ultima partita" in m:
                self.put(comp, 'roundDates.lastMatch', typed("Data dell'ultima partita? (GG/MM/AAAA)", iso, 'Esempio 29/05/2027.', *head))
            elif 'giorni di gara' in m:
                self.put(comp, 'weekdays', typed('In quali giorni si gioca? (esempio SAB DOM)', weekdays, 'LUN MAR MER GIO VEN SAB DOM.', *head))
            elif 'si portano' in m:
                self.put(comp, 'format.stage2.carryStage1Results',
                         yes('I punti della prima fase si portano nella seconda?', *head))
            elif 'due gironi' in m or 'incontri della seconda fase' in m:
                for side, label in (('top', 'alto'), ('bottom', 'basso')):
                    clubs = typed('Seconda fase, girone %s: quante squadre?' % label, number(2, 62), 'Un numero.', *head)
                    meet = typed('Seconda fase, girone %s: quante volte si incontrano?' % label, number(1, 4), 'Da 1 a 4.')
                    self.put(comp, 'format.stage2.' + side, {'clubs': clubs, 'meetings': meet})
            elif 'prima fase (serve' in m:
                last = typed('Data dell\'ultima partita della PRIMA fase? (GG/MM/AAAA)', iso, 'Esempio 28/02/2027.', *head)
                self.put(comp, 'regularStage.dates', [{'date': last}])
            else:
                block(*head, 'Questo non si puo inserire con una risposta: il motore non lo sa ancora convertire.')

    def match_rules(self, entry, comp):
        sections = list(entry.get('auditPayloads') or []) + self.linked(entry['key'], comp)
        if evidence_ce._pick(sections, ('match.bench', 'match.benchMaximum', 'regulation.match.benchMaximum')) is not None:
            return
        bench, subs = self.bench_and_subs(entry['name'])
        self.put(comp, 'match.bench', bench)
        self.put(comp, 'match.subs', subs)
        if 'regulation' not in comp['approved']:
            comp['approved'].append('regulation')
            self.save()

    def bench_and_subs(self, name):
        def pair(s):
            if not s:
                return ()
            bits = s.split()
            if len(bits) == 2 and all(b.isdigit() for b in bits) and 1 <= int(bits[1]) <= int(bits[0]) <= 15:
                return int(bits[0]), int(bits[1])
            return None

        got = typed('Scrivi PANCHINA e SOSTITUZIONI (esempio 9 5), oppure INVIO = standard 7 5', pair,
                    'Due numeri: panchina e sostituzioni.', name.upper() + ': MANCA LA REGOLA di panchina e sostituzioni.')
        return got or (7, 5)

    # ------------------------------------------------------------ play-offs, cups, supercups
    def one_round(self, head, previous):
        """Legs, dates and drawn-match rules of one knockout round."""
        legs = 2 if yes('Si gioca andata e ritorno? (N = partita secca)', head) else 1

        def window(s):
            days = [iso(x) for x in s.split()]
            if not days or None in days or len(days) > 2 or (legs == 2 and len(days) != 2):
                return None
            first, last = days[0], days[-1]
            return (first, last) if previous < first <= last else None

        first, last = typed('Date? (GG/MM/AAAA, oppure DAL e AL: due date)', window,
                            'Le date devono seguire il turno precedente; con andata e ritorno servono due date.', head)
        extra = yes('In caso di parita si giocano i SUPPLEMENTARI? (N = subito rigori)', head)
        away = legs == 2 and yes('Vale la regola dei GOL IN TRASFERTA?', head)
        return {'first': first, 'last': last, 'legs': legs, 'extra_time': int(extra), 'away_goals': int(away)}

    def rounds(self, name, count):
        """The rounds of a play-off between the first `count` clubs."""
        total = evidence_publish.round_count(count)
        out = []
        for i in range(total):
            label = {1: 'FINALE', 2: 'SEMIFINALI', 3: 'QUARTI', 4: 'OTTAVI'}.get(total - i, 'TURNO %d' % (i + 1))
            head = '%s - %s (turno %d di %d)' % (name.upper(), label, i + 1, total)
            out.append(self.one_round(head, out[-1]['last'] if out else ''))
        return out

    def cup_rounds(self, name, clubs):
        """Round by round: which clubs come in (preliminary rounds, later entries), then its rules."""
        remaining, through, out = list(clubs), 0, []
        while remaining or through > 1:
            head = '%s - TURNO %d' % (name.upper(), len(out) + 1)
            entering = []
            turns_left = 8 - len(out)            # the engine takes entries up to the 8th round
            if remaining:
                rows = ['%3d. %s' % (i, c) for i, c in enumerate(remaining, 1)]

                def pick(s):
                    bits = s.replace(',', ' ').split()
                    if s.upper() == 'T':
                        chosen = list(remaining)
                    elif s.upper() == 'N':
                        chosen = []
                    elif bits and all(b.isdigit() and 1 <= int(b) <= len(remaining) for b in bits)                             and len(set(bits)) == len(bits):
                        chosen = [remaining[int(b) - 1] for b in bits]
                    else:
                        return None
                    total = through + len(chosen)
                    if total < 2 or total % 2 or not evidence_publish.can_finish(
                            total // 2, len(remaining) - len(chosen), turns_left - 1):
                        return None
                    return chosen

                entering = typed('Chi ENTRA in questo turno?  Numeri, T = tutte le rimaste, N = nessuna', pick,
                                 'Gia in corsa: %d. Il totale deve essere PARI, e alla fine deve restare '
                                 'una finale a due.' % through,
                                 head, 'Squadre gia in corsa dal turno precedente: %d' % through,
                                 'Le squadre che NON scegli entrano piu avanti.', *rows)
            playing = through + len(entering)
            remaining = [x for x in remaining if x not in entering]
            head += ' (%d squadre, %d partite)' % (playing, playing // 2)
            rules = self.one_round(head, out[-1]['last'] if out else '')
            rules['enter'] = entering
            out.append(rules)
            through = playing // 2
        return out

    def league_size(self, key, entries):
        clubs = self.doc['competitions'][key].get('clubs') or []
        name = entries[key]['name'].upper()
        return len(clubs) or typed('Quante squadre ha %s?' % name, number(2, 64), 'Da 2 a 64.')

    def qualification(self, name, number_of_round, clubs, entries):
        """From the second edition: how the places of one round's entries are earned."""
        leagues = sorted(self.doc['competitions'])
        cups = sorted(k for k, c in (self.doc.get('cups') or {}).items() if c['kind'] == 'cup')
        out, left = [], len(clubs)
        while left:
            head = ['%s: DAL SECONDO ANNO, chi entra al TURNO %d?' % (name.upper(), number_of_round),
                    'Posti ancora da assegnare: %d' % left, '',
                    '1 = le stesse squadre di quest anno']
            allowed = ['1'] if not out else []
            if leagues:
                head += ['2 = TUTTE le squadre di un campionato', '3 = alcune POSIZIONI di classifica']
                allowed += ['2', '3']
            if cups:
                head += ['4 = la vincitrice di una coppa']
                allowed += ['4']
            if out:
                head[3] = ''
            head += ['5 = alcune squadre FISSE, sempre le stesse']
            allowed += ['5']
            if leagues:
                head += ['', 'Consiglio: usa le POSIZIONI (3), anche per il campionato inferiore: cosi nessuna',
                         'squadra viene contata due volte, anche dopo promozioni e retrocessioni.']
            way = typed('Scegli il numero', lambda s: s if s in allowed else None, 'Un numero della lista.', *head)
            if way == '1':
                return [{'type': 'same'}]
            if way == '5':
                def some(s):
                    bits = s.replace(',', ' ').split()
                    if not bits or len(bits) > left or len(set(bits)) != len(bits) or not all(
                            b.isdigit() and 1 <= int(b) <= len(clubs) for b in bits):
                        return None
                    return [clubs[int(b) - 1] for b in bits]

                fixed = typed('Quali squadre entrano SEMPRE? Numeri separati da spazio', some,
                              'Numeri della lista, al massimo %d.' % left,
                              *['%3d. %s' % (i, c) for i, c in enumerate(clubs, 1)])
                out.append({'type': 'fixed', 'clubs': fixed})
                left -= len(fixed)
                continue
            options = cups if way == '4' else leagues
            names = ['%3d. %s' % (i, entries[k]['name'].upper()) for i, k in enumerate(options, 1)]
            key = options[0] if len(options) == 1 else options[
                typed('Quale? NUMERO', number(1, len(options)), 'Un numero della lista.', *names) - 1]
            if way == '4':
                out.append({'type': 'cup', 'cup': key})
                left -= 1
                continue
            size = self.league_size(key, entries)
            if way == '2':
                if size > left:
                    ui('QUEL CAMPIONATO HA %d SQUADRE, MA I POSTI SONO %d. SCEGLI ALTRO.' % (size, left))
                    continue
                out.append({'type': 'members', 'league': key, 'count': size})
                left -= size
                continue

            def span(s):
                bits = s.replace('-', ' ').split()
                if not bits or len(bits) > 2 or not all(b.isdigit() for b in bits):
                    return None
                first, last = int(bits[0]), int(bits[-1])
                return (first, last) if 1 <= first <= last <= size and last - first < left else None

            first, last = typed('Quali posizioni? (es. 1 oppure 1-4)', span,
                                'Posizioni da 1 a %d, al massimo %d squadre.' % (size, left),
                                entries[key]['name'].upper())
            out.append({'type': 'rank', 'league': key, 'from': first, 'to': last})
            left -= last - first + 1
        return out

    def playoff(self, entry, comp):
        """A league the research says has a play-off: played as a knockout of the top clubs after the table."""
        key = entry['key']
        sections = list(entry.get('auditPayloads') or []) + self.linked(key, comp)
        if not evidence_ce._pick(sections, ('format.stages', 'format.playoff')) and key not in (self.doc.get('playoffs') or {}):
            return True
        if key in (self.doc.get('playoffs') or {}):
            return True
        name = entry['name'].upper()
        if not yes('E un playoff tra le PRIME in classifica, a eliminazione diretta?',
                   name + ': il campionato ha una fase di PLAYOFF.',
                   'Altri tipi (gironi, salvezza, promozione) non si possono ancora inserire.'):
            return False
        teams = typed('Quante squadre vanno ai playoff?', number(2, 32), 'Da 2 a 32.', name)
        rounds = self.rounds(name + ' PLAYOFF', teams)
        bench, subs = self.bench_and_subs(name + ' PLAYOFF')
        self.doc.setdefault('playoffs', {})[key] = {'teams': teams, 'rounds': rounds,
                                                    'match': {'bench': bench, 'subs': subs}}
        self.put(comp, 'playoffAsCup', True)
        return True

    def test_clubs(self, name):
        """Clubs that are not in the game and only play cups: created with TEST players."""
        def names(s):
            if s.upper() == 'N':
                return []
            out = [native_clubs.ascii_upper(x.strip(), 16) for x in s.split(',') if x.strip()]
            return out if out and all(out) and len(set(out)) == len(out) and all(
                not x.isdigit() for x in out) else None

        added = typed('Squadre NON presenti nel gioco da creare con giocatori TEST? Nomi separati da VIRGOLA, '
                      'N = nessuna', names, 'Scrivi i nomi separati da virgola (massimo 16 lettere), oppure N.',
                      name + ': SQUADRE DI CATEGORIE INFERIORI.')
        if added:
            have = self.doc.setdefault('testClubs', [])
            have += [x for x in added if x not in have]

    def game_clubs(self, planned):
        names = list(evidence_publish.keys_by_name(self.root, self.country_name)) + list(self.doc.get('testClubs') or [])
        known = {native_clubs.ascii_upper(n, 16) for n in names}
        for comp in planned.values():
            names += [c['name'] for c in comp.get('clubs') or [] if native_clubs.ascii_upper(c['name'], 16) not in known]
        return sorted(set(names))

    def cup(self, key, entry, cups_keys, entries):
        if key in (self.doc.get('cups') or {}):
            return
        name = entry['name'].upper()
        heading(entry['name'])
        kind = 'supercup' if entry['category'] == 'SUPERCUP_OR_INTERCONTINENTAL' else 'cup'
        if not yes('Vuoi inserire questa competizione?', name + (' (supercoppa)' if kind == 'supercup' else ' (coppa)')):
            return
        if kind == 'cup':
            self.test_clubs(name)
        clubs = self.game_clubs(self.doc['competitions'])
        if not clubs:
            block(name + ': nel gioco non ci sono ancora squadre di questo paese. Inserisci prima i campionati.')
            return
        rows = ['%3d. %s' % (i, c) for i, c in enumerate(clubs, 1)]

        def pick(s):
            if s.upper() == 'T' and kind == 'cup':
                return list(clubs)
            bits = s.replace(',', ' ').split()
            if not bits or not all(b.isdigit() and 1 <= int(b) <= len(clubs) for b in bits) or len(set(bits)) != len(bits):
                return None
            chosen = [clubs[int(b) - 1] for b in bits]
            return chosen if (len(chosen) == 2 if kind == 'supercup' else 2 <= len(chosen) <= 64) else None

        chosen = typed('Chi partecipa quest anno? ' + ('DUE numeri (prima la squadra di casa)' if kind == 'supercup'
                       else 'Numeri separati da spazio, oppure T = tutte (anche quelle dei turni preliminari)'),
                       pick, 'Numeri della lista, senza ripetizioni.', name + ': MANCANO LE PARTECIPANTI.', *rows)
        if kind == 'supercup':
            rules = self.one_round(name + ' - PARTITA', '')
            rules['enter'] = chosen
            record = {'kind': kind, 'clubs': chosen, 'rounds': [rules]}
        else:
            record = {'kind': kind, 'clubs': chosen, 'rounds': self.cup_rounds(name, chosen)}
        bench, subs = self.bench_and_subs(name)
        record['match'] = {'bench': bench, 'subs': subs}
        if kind == 'cup':
            record['yellows'] = typed(
                'Dopo quante AMMONIZIONI scatta la squalifica? Un numero, oppure N = nessuna regola',
                lambda s: 0 if s.upper() == 'N' else number(1, 10)(s), 'Un numero da 1 a 10, oppure N.',
                name + ': AMMONIZIONI nella coppa (una giornata di squalifica).')
            for i, rules in enumerate(record['rounds']):
                if rules['enter']:
                    rules['next'] = self.qualification(name, i + 1, rules['enter'], entries)
        elif self.doc['competitions']:
            leagues = sorted(self.doc['competitions'])
            others = sorted(k for k, c in (self.doc.get('cups') or {}).items() if c['kind'] == 'cup')
            if others and yes('Dal secondo anno partecipano campione e vincitrice della coppa?', name):
                record['double'] = {'1': 'league', '2': 'cup'}[typed(
                    'Scegli il numero', lambda s: s if s in ('1', '2') else None, 'Scrivi 1 oppure 2.',
                    name + ': se la STESSA squadra vince campionato e coppa, chi e l altra finalista?', '',
                    '1 = la seconda del CAMPIONATO', '2 = la seconda della COPPA')]
                record['cup'] = others[0]
                record['league'] = leagues[0] if len(leagues) == 1 or yes(
                    'Il campione e quello di %s?' % entries[leagues[0]]['name'].upper()) else leagues[1]
        self.doc.setdefault('cups', {})[key] = record
        self.save()

    # ------------------------------------------------------------ correcting an answer
    def answers(self):
        """-> [(text, undo)] of everything already answered."""
        out = []

        def add(text, holder, *keys):
            out.append((text[:110], lambda: [holder.pop(k, None) for k in keys]))

        for key, comp in self.doc['competitions'].items():
            label = key.split(':')[-1].upper()
            for field in list(comp.get('approved') or []):
                out.append(('%s: dato non confermato accettato: %s' % (label, WHAT.get(field, field)),
                            lambda c=comp, f=field: c['approved'].remove(f)))
            for path, value in (comp.get('set') or {}).items():
                add('%s: %s = %s' % (label, path, json.dumps(value, ensure_ascii=False)), comp['set'], path)
            if comp.get('clubs'):
                add('%s: elenco squadre (%d)' % (label, len(comp['clubs'])), comp, 'clubs')
            for club in comp.get('clubs') or []:
                if 'squad' in club:
                    add('%s: rosa di %s' % (label, club['name']), club, 'squad', 'addPlayers')
                if 'kit' in club or 'kitOverride' in club:
                    add('%s: maglie di %s' % (label, club['name']), club, 'kit', 'kitOverride')
                if 'coach' in club or 'coachName' in club:
                    add('%s: allenatore di %s %s' % (label, club['name'], club.get('coachName', '')), club, 'coach', 'coachName')
        for section, title in (('cups', 'coppa'), ('playoffs', 'playoff')):
            for key in list(self.doc.get(section) or {}):
                add('%s: tutte le risposte (%s)' % (key.split(':')[-1].upper(), title), self.doc[section], key)
        if self.doc.get('movement') is not None:
            add('Promozioni e retrocessioni', self.doc, 'movement')
        return out

    def corrections(self):
        if not self.answers() or not yes('Vuoi CORREGGERE una risposta gia data?', 'Se NO continuo con i dati mancanti.'):
            return
        while True:
            items = self.answers()
            rows = ['%3d. %s' % (i, text) for i, (text, _) in enumerate(items, 1)]

            def pick(s):
                if s.upper() == 'F':
                    return -1
                return int(s) - 1 if s.isdigit() and 1 <= int(s) <= len(items) else None

            n = typed('Quale vuoi rifare?  NUMERO, oppure F = FINE', pick, 'Un numero della lista, oppure F.',
                      'RISPOSTE GIA DATE.', *rows, '',
                      'Le ROSE delle squadre gia entrate nel gioco non vengono rifatte,',
                      'e una competizione gia pubblicata non viene cancellata.')
            if n < 0:
                return
            items[n][1]()
            # a removed play-off needs the league's play-off question again
            for key, comp in self.doc['competitions'].items():
                if key not in (self.doc.get('playoffs') or {}):
                    (comp.get('set') or {}).pop('playoffAsCup', None)
            self.save()
            ui('Cancellata: te la richiedo tra poco.')

    # ------------------------------------------------------------ clubs
    def participants(self, entry, comp):
        if comp.get('clubs'):
            return True
        sections = list(entry.get('auditPayloads') or []) + self.linked(entry['key'], comp)
        count = evidence_ce._pick(sections, ('format.stage1.teams', 'format.regularStage.teams', 'format.teams', 'format.clubs'))
        groups = {}
        for club in self.research.imported.values():
            for m in club.get('memberships') or []:
                if str(m.get('season', '')).startswith('2026'):
                    groups.setdefault((m.get('level') or 0, str(m.get('competitionId'))), []).append(club['name'])
        names = []
        for (level, ident), clubs in sorted(groups.items()):
            clubs = sorted(set(clubs))
            if yes('E questo l\'elenco delle squadre di %s?' % entry['name'].upper(),
                   'Dalla ricerca (livello %s, %d squadre, ne servono %s):' % (level, len(clubs), count), *['  ' + c for c in clubs]):
                names = clubs
                break
        while isinstance(count, int) and len(names) != count:
            if len(names) < count:
                names.append(typed('Scrivi il nome della squadra mancante %d di %d' % (len(names) + 1, count),
                                   lambda s: s if s and s not in names else None, 'Un nome non ripetuto.',
                                   entry['name'].upper() + ': MANCA UNA SQUADRA.'))
            else:
                drop = choose('SQUADRA DI TROPPO (scegli quella da TOGLIERE)', entry['name'].upper(), names)
                if drop:
                    names.remove(drop)
        if not names:
            return False
        short = {}
        for n in names:
            game = n
            while len(native_clubs.ascii_upper(game, 40)) > 16 or native_clubs.ascii_upper(game, 16) in short:
                game = typed('Nome nel gioco (massimo 16 lettere) per %s?' % n,
                             lambda s: s if 0 < len(native_clubs.ascii_upper(s, 40)) <= 16
                             and native_clubs.ascii_upper(s, 16) not in short else None, 'Massimo 16 lettere, non ripetuto.')
            short[native_clubs.ascii_upper(game, 16)] = n
        comp['clubs'] = [{'name': g, 'research': n} for g, n in short.items()]
        self.save()
        return True

    def club(self, club):
        """Squad, kit, coach and the missing players of one club not yet in the game."""
        name = club.get('research') or club['name']
        if not club.get('squad'):
            if self.research.official.get(name):
                club['squad'] = {'from': 'official', 'club': name}
            else:
                found = match_name(name, self.research.imported)
                if not found and self.research.imported:
                    found = choose('ROSA', name, list(self.research.imported))
                club['squad'] = {'from': 'import', 'club': found} if found else {'from': 'typed', 'club': name}
            self.save()
        usable = [p for p in self.research.squad(club['squad']) + club.get('addPlayers', [])
                  if native_clubs.nat_index(self.table, p['nat']) is not None]
        self.complete_squad(club, usable)
        if 'kit' not in club:
            club['kit'] = match_name(name, self.research.kits)
            if not club['kit'] and self.research.kits:
                club['kit'] = choose('MAGLIE', name, list(self.research.kits)) or None
            self.save()
        row = self.research.kits.get(club.get('kit')) or {}
        for side, key, label in (('home', 'primary', 'di casa'), ('away', 'secondary', 'di trasferta')):
            if row.get(side) is None and key not in club.setdefault('kitOverride', {}):
                def colours(s):
                    if not s:
                        d = evidence_publish.PROVISIONAL_KIT[0 if key == 'primary' else 1]
                        return [d['basic'], d['stripes'], d['shirt_type']]
                    bits = s.split()
                    ok = len(bits) == 3 and all(b.isdigit() for b in bits)
                    return [int(b) for b in bits] if ok and int(bits[0]) < 16 and int(bits[1]) < 16 and int(bits[2]) < 4 else None

                club['kitOverride'][key] = typed(
                    'Scrivi COLORE COLORE2 TIPO (esempio 3 1 0), oppure INVIO = maglia provvisoria', colours,
                    'Tre numeri: colori da 0 a 15, tipo da 0 a 3.', name.upper() + ': MANCA LA MAGLIA ' + label + '.',
                    'Colori: 1 bianco, 2 nero, 3 arancio, 4 rosso, 5 blu, 9 e 10 altri colori OG.')
                self.save()
        if 'coach' not in club:
            club['coach'] = match_name(name, self.research.appointments)
            appointment = self.research.appointments.get(club['coach'] or '')
            if not appointment or not native_clubs.ascii_upper(appointment['coachNameRef'], 22):
                typed_name = answer('Nome dell\'allenatore? (INVIO = nome provvisorio)', name.upper() + ': MANCA L\'ALLENATORE.')
                if native_clubs.ascii_upper(typed_name, 22):
                    club['coachName'] = typed_name[:23]
            self.save()

    def complete_squad(self, club, usable):
        have = len(usable)
        if have >= 16:
            return
        name = (club.get('research') or club['name']).upper()
        known = {p['name'] for p in usable} | {p['name'] for p in club.get('addPlayers', [])}

        def role_nation(s):
            if not s:
                return ()
            bits = s.upper().split()
            if len(bits) == 2 and bits[0] in POSITIONS and native_clubs.nat_index(self.table, bits[1]) is not None:
                return bits[0], bits[1]
            return None

        hint = 'Ruoli: %s. Nazione: sigla di tre lettere (esempio %s).' % (' '.join(POSITIONS), self.country)
        pending = []
        if club['squad']['from'] == 'import':
            for p in self.research.imported[club['squad']['club']]['players']:
                code = (p.get('positionCandidate') or {}).get('swosCode')
                pending.append((p['name'], POSITIONS[code] if isinstance(code, int) and 0 <= code < 8 else ''))
        for player, pos in pending:
            if have >= 16:
                return
            if player in known:
                continue
            got = typed('Scrivi RUOLO NAZIONE per %s, oppure INVIO = non usarlo' % player, role_nation, hint,
                        '%s: %d giocatori completi su 16.' % (name, have),
                        'A %s manca %s.' % (player, 'la nazione' if pos else 'il ruolo o la nazione'),
                        ('Ruolo trovato: ' + pos) if pos else hint)
            if got:
                club.setdefault('addPlayers', []).append({'no': None, 'pos': got[0], 'name': player, 'nat': got[1]})
                known.add(player)
                have += 1
                self.save()
        while have < 16:
            def full(s):
                bits = s.rsplit(' ', 2)
                if len(bits) != 3 or not bits[0] or bits[0] in known or not role_nation(' '.join(bits[1:])):
                    return None
                return bits[0], bits[1].upper(), bits[2].upper()

            player, pos, nat = typed('Scrivi NOME COGNOME RUOLO NAZIONE', full, hint,
                                     '%s: MANCA UN GIOCATORE (%d su 16).' % (name, have), hint)
            club.setdefault('addPlayers', []).append({'no': None, 'pos': pos, 'name': player, 'nat': nat})
            known.add(player)
            have += 1
            self.save()

    # ------------------------------------------------------------ promotion
    def movement(self, keys, entries):
        if len(keys) != 2 or self.doc.get('movement') is not None:
            return
        first, second = (entries[k]['name'].upper() for k in keys)
        if not yes('Ci sono promozioni e retrocessioni tra %s e %s?' % (first, second), 'REGOLA DI PROMOZIONE.'):
            self.doc['movement'] = []
            self.save()
            return
        upper = keys[0] if yes('La divisione superiore e %s?' % first) else keys[1]
        lower = keys[1] if upper == keys[0] else keys[0]
        rule = {'upper': upper, 'lower': lower,
                'direct': typed('Quante squadre salgono (e scendono) direttamente?', number(0, 8), 'Da 0 a 8.')}
        if yes('C\'e uno spareggio?'):
            def window(s):
                bits = s.split()
                if len(bits) != 2 or not all(re.fullmatch(r'\d\d/\d\d', b) for b in bits):
                    return None
                out = ['%s-%s' % (b[3:], b[:2]) for b in bits]
                return out if all(iso('2027-' + d) for d in out) else None

            rule['playoff'] = {
                'upperRank': typed('Quale posto della divisione superiore va allo spareggio?', number(1, 64), 'Un numero.'),
                'lowerRank': typed('Quale posto della divisione inferiore va allo spareggio?', number(1, 64), 'Un numero.'),
                'window': typed('Tra quali date si gioca? (GG/MM GG/MM, esempio 05/06 20/06)', window, 'Esempio 05/06 20/06.')}
        self.doc['movement'] = [rule]
        self.save()

    # ------------------------------------------------------------ the run
    def run(self, match):
        entries = {e['key']: e for e in candidate_registration.reviewed(
            self.root, lambda **k: k.get('country') == self.country, self.country,
            frozen=self.research.frozen_evidence)}
        leagues = [k for k, e in sorted(entries.items()) if e['category'] == 'LEAGUE_DIVISION'
                   and match(world='2627', country=self.country, confederation='NATIONAL', key=k, name=e['name'])]
        # cups before supercups: a supercup may take the cup winner
        cups = sorted((k for k, e in entries.items() if e['category'] != 'LEAGUE_DIVISION'
                       and match(world='2627', country=self.country, confederation='NATIONAL', key=k, name=e['name'])),
                      key=lambda k: (entries[k]['category'] == 'SUPERCUP_OR_INTERCONTINENTAL', k))
        if not leagues and not cups:
            block(self.country_name.upper() + ': nessuna competizione riconosciuta dalla ricerca in questa selezione.')
            return False
        self.corrections()
        for key in leagues:
            entry = entries[key]
            comp = self.doc['competitions'].get(key) or {'approved': [], 'clubs': []}
            heading(entry['name'])
            self.doc['competitions'][key] = comp
            self.confirm_unconfirmed(entry, comp)
            if not self.playoff(entry, comp):
                block(entry['name'].upper() + ': con questo tipo di playoff non si puo ancora inserire.')
                if not comp.get('clubs'):
                    del self.doc['competitions'][key]
                    self.save()
                continue
            left = self.missing_values(entry, comp)
            left = [m for m in left if '(serve V' not in m]
            refused = [f for f in evidence_ce.NEEDED if entry['fields'].get(f) not in ('V', 'NA') and f not in comp['approved']]
            if refused or left:
                block(entry['name'].upper() + ': NON SI PUO ANCORA INSERIRE.',
                      *['  manca ' + WHAT.get(f, f) for f in refused], *['  ' + m for m in left])
                if not comp.get('clubs'):
                    del self.doc['competitions'][key]
                    self.save()
                continue
            self.match_rules(entry, comp)
            if not self.participants(entry, comp):
                block(entry['name'].upper() + ': senza squadre non si inserisce.')
                del self.doc['competitions'][key]
                continue
            present = evidence_publish.keys_by_name(self.root, self.country_name)
            natives = native_clubs.native_index('2627')
            for club in comp['clubs']:
                if native_clubs.ascii_upper(club['name'], 16) in present or club.get('native'):
                    continue
                key_name = re.sub(r'[^a-z0-9]+', '', club['name'].lower())
                if club_drafts.is_native(club['name'], set(natives)):      # the writer's own test: same or contained
                    hit = natives.get(key_name) or next(
                        v for n, v in sorted(natives.items()) if len(n) >= 6 and (key_name in n or n in key_name))
                    found = hit[2]['team']['team_name']
                    if yes('E la stessa squadra? Se SI uso quella del gioco, senza ricrearla.',
                           '%s: nel gioco esiste gia %s (%s).' % (club['name'].upper(), found, hit[0].name)):
                        club['name'], club['native'] = found, True
                        self.save()
                    else:
                        block(club['name'].upper() + ': il nome si confonde con una squadra esistente, non posso crearla.')
                    continue
                self.club(club)
        self.movement([k for k in leagues if k in self.doc['competitions']], entries)
        for key in cups:
            self.cup(key, entries[key], cups, entries)
        if not self.doc['competitions'] and not self.doc.get('cups'):
            return False
        self.save()
        return True


def run(country, match, root=evidence_publish.ROOT):
    """-> True when there is an approval to publish for this country."""
    session = Session(country, root)
    heading('DATI MANCANTI - ' + session.country_name)
    ui('Ti chiedo una cosa alla volta. I dati gia completi non vengono richiesti.')
    try:
        return session.run(match)
    except Stop:
        block('FERMATO. Le risposte date sono salvate: ripetendo la selezione riparto da qui.',
              'Per ora non inserisco questo paese.')
        return False


def selftest():
    assert iso('05/09/2026') == '2026-09-05' and iso('31/02/2027') is None
    assert weekdays('sab, dom') == ['SAT', 'SUN'] and weekdays('xx') is None
    assert match_name('Life FC', ['LIFE', 'Visakha']) == 'LIFE' and match_name('United', ['A United', 'B United']) is None
    print('PASS evidence_ask: answer parsing and exact name matching')


if __name__ == '__main__':
    selftest()
