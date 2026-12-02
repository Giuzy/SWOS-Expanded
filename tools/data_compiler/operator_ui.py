"""Short operator console. Full technical stdout remains available to the BAT logger."""
import json
import os
from collections import Counter

MARK = '@@SWOS_UI@@ '
FIELD_LABELS = {
    'name': 'DENOMINAZIONE', 'identity': 'IDENTITA',
    'participants': 'PARTECIPANTI', 'format': 'FORMATO',
    'regulation': 'REGOLAMENTO', 'movement': 'PROMOZIONI / RETROCESSIONI',
    'qualification': 'QUALIFICAZIONI', 'july1': 'STATO AL 1 LUGLIO',
    'roundDates': 'DATE TURNI', 'competitionDays': 'GIORNI DI GARA',
    'calendar': 'CALENDARIO (LEGACY)', 'evolution': 'EVOLUZIONE',
    'seasonChange': 'CHIUSURA / RINNOVO',
}


def ui(text=''):
    for line in str(text).split('\n'):
        print((MARK if os.environ.get('SWOS_INSERT_UI') == '1' else '') + line, flush=True)


def heading(text):
    ui()
    ui('=' * 64)
    ui(text.upper())
    ui('=' * 64)


def ask(text):
    ui(text)
    return input().strip()


def country_options(root):
    import definition_preview as dp
    from matrix_storage import raw
    codes = dp.catalogue_countries(raw(dp.MATRIX))
    records = json.loads((root / 'docs/NATIONAL_ROSTER_SOURCE_MAP_2627.json').read_text(encoding='utf-8'))['records']
    names = {r['fifa']: r['source']['name'] for r in records}
    names.update(GLOBAL_2627='INTERNAZIONALI 2627', GLOBAL_9697='INTERNAZIONALI 9697')
    return [(c, names.get(c, c)) for c in sorted(codes, key=lambda c: (names.get(c, c), c))]


def choose_country(root):
    choices = country_options(root)
    heading('PAESI DISPONIBILI')
    cells = ['%3d. %-3s %-19s' % (i, code, name[:19]) for i, (code, name) in enumerate(choices, 1)]
    for j in range(0, len(cells), 2):
        ui('  '.join(cells[j:j+2]))
    while True:
        s = ask('NUMERO O SIGLA DEL PAESE (0 = INDIETRO):').upper()
        if s == '0':
            return None
        if s.isdigit() and 1 <= int(s) <= len(choices):
            return choices[int(s)-1][0]
        if s in {c for c, _ in choices}:
            return s
        ui('SCELTA NON VALIDA.')


def wanted_fields(row, fields=None):
    """Same applicability as the strict collector, including the legacy calendar."""
    from gap_fields import wanted
    st = dict(row.get('fields', {}))
    st.update(row.get('operationalFields', {}))
    scope = set(FIELD_LABELS if fields is None else fields)
    result = wanted(row, tuple(k for k in FIELD_LABELS if k != 'calendar' and k in scope))
    if ('calendar' in scope and st.get('calendar') in ('P', 'I')
            and not all(st.get(k) == 'V' for k in ('roundDates', 'competitionDays'))):
        result.append('calendar')
    return result


def group(row):
    return row.get('technicalIdentity', {}).get('country') or row.get('country') or 'GLOBAL_' + row['world']


def gap_counts(rows, country=None):
    return Counter(k for row in rows if row['world'] == '2627'
                   and (not country or group(row) == country) for k in wanted_fields(row))


def choose_fields(root, country=None):
    from matrix_storage import read_matrix
    matrix = read_matrix(root / 'docs/competition_research/closure/AUTOMATIC_INSERTION.json')
    rows = [r for r in matrix['rows'] + matrix.get('ceOnlyEntries', [])
            if r['world']=='2627' and (not country or group(r)==country)]
    counts = gap_counts(rows, country)
    fields = [k for k in FIELD_LABELS if counts[k]]
    heading('RICERCA MIRATA - CAMPI MANCANTI 2627')
    if not fields:
        if not rows:
            ui('NESSUNA RIGA CANONICA NELLA SELEZIONE: IDENTITA DELLE FONTI DA VERIFICARE.')
        else:
            ui('NESSUN CAMPO RICERCABILE NELLE RIGHE CANONICHE; NON E UNA CERTIFICAZIONE CE.')
        return ()
    for i, k in enumerate(fields, 1):
        ui('%2d. %-29s %5d' % (i, FIELD_LABELS[k], counts[k]))
    ui('LE CIFRE INDICANO COMPETIZIONI CON LACUNE, NON DATI VERIFICATI.')
    while True:
        s = ask('NUMERI SEPARATI DA VIRGOLA (T = TUTTI, 0 = INDIETRO):').upper()
        if s == '0':
            return ()
        if s == 'T':
            return tuple(fields)
        bits = [x.strip() for x in s.split(',')]
        if bits and all(x.isdigit() and 1 <= int(x) <= len(fields) for x in bits):
            return tuple(dict.fromkeys(fields[int(x)-1] for x in bits))
        ui('SCELTA NON VALIDA.')


def progress(label, done, total):
    if total and (done == 1 or done == total or done % max(1, total // 10) == 0):
        width = 20
        fill = width * done // total
        ui('%s [%s%s] %d/%d' % (label, '#' * fill, '-' * (width-fill), done, total))


def result_line(line):
    """Bounded human summary of one technical RESULT line."""
    if not line.startswith(('RESULT ', 'CLUB NUOVI (dominio K):')):
        return
    heading(line.split('|', 1)[0].split(':', 1)[0])
    parts = line.split('|')
    if '=' in parts[0]:
        ui(parts[0].strip().upper()[:110])
    for part in parts[1:]:
        ui('  ' + part.strip().upper()[:110])


def selftest():
    from unittest.mock import patch
    row = {'world': '2627', 'country': 'ITA', 'fields': {'name':'V', 'format':'P', 'july1':'?','calendar':'P'},
           'operationalFields': {'roundDates':'V','competitionDays':'V'}}
    assert wanted_fields(row, ('format','name','july1','calendar')) == ['format']
    assert gap_counts([row, dict(row, world='9697')], 'ITA')['format'] == 1
    assert not gap_counts([row], 'ENG')
    print('PASS operator UI field scope and July applicability')
