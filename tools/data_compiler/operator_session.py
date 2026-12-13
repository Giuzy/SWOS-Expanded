"""Persistent inserter session, separate from the data writers."""
from operator_ui import heading, ui

MENU = ('1 - INSERISCI TUTTO IL VERIFICATO\n'
        '2 - INSERISCI PER PAESE / CONFEDERAZIONE / COMPETIZIONE\n'
        '3 - VERIFICA DATI E LACUNE (SOLA LETTURA)\n'
        '4 - RICERCA MIRATA PER CAMPO\n'
        '5 - VISUALIZZA SOLTANTO I BLOCCHI\n'
        '6 - IMPORTA FILE PREFERITI / CREA LACUNE PER PAESE\n'
        '7 - LOTTO PAESI 2627 / QA WINDOWS\n'
        '0 - ESCI')
POST_CHECK = ('1 - INSERISCI IL VERIFICATO NELLA STESSA SELEZIONE\n'
              '2 - VISUALIZZA I BLOCCHI (C, K, R, S)\n'
              '3 - RICERCA MIRATA PER CAMPO\n'
              '4 - RIPETI VERIFICA\n'
              '0 - MENU PRINCIPALE')


def session(prompt, select, execute, research, blockers, bookmarks=None, batch=None):
    """Only explicit main-menu exit ends a successful interactive session.
    A fatal exception is not swallowed: the runner retains its diagnostic.
    Re-execution uses a fresh plan from the same predicate, not old output.
    """
    while True:
        heading('SWOS EXPANDED - INSERIMENTO DATI')
        mode = prompt(MENU)
        if mode == '0':
            return 0
        if mode == '4':
            research()
            continue
        if mode == '5':
            blockers()
            continue
        if mode == '6' and bookmarks is not None:
            bookmarks()
            continue
        if mode == '7' and batch is not None:
            batch()
            continue
        if mode not in ('1', '2', '3'):
            ui('SCELTA NON VALIDA.')
            continue
        choice = select(mode)
        if choice is None:
            continue
        execute(mode, choice)
        if mode != '3':
            continue
        while True:
            heading('DOPO LA VERIFICA')
            action = prompt(POST_CHECK)
            if action == '0':
                break
            if action == '1':
                execute('2', choice)
            elif action == '2':
                blockers(choice)
            elif action == '3':
                research()
            elif action == '4':
                execute('3', choice)
            else:
                ui('SCELTA NON VALIDA.')


def selftest():
    events = []
    choice = object()
    answers = iter(('3','1','2','3','4','0','4','5','2','0'))
    from contextlib import redirect_stdout
    from io import StringIO
    with redirect_stdout(StringIO()):
        assert session(lambda _: next(answers), lambda m: choice if m=='3' else None,
                       lambda m,c: events.append((m,c)), lambda: events.append('research'),
                       lambda c=None: events.append(('blockers',c))) == 0
    assert events == [('3',choice),('2',choice),('blockers',choice),'research',('3',choice),
                      'research',('blockers',None)]
    answers=iter(('6','0'))
    with redirect_stdout(StringIO()):
        assert session(lambda _:next(answers),lambda m:None,lambda m,c:None,
                       lambda:None,lambda c=None:None,lambda:events.append('bookmarks'))==0
    assert events[-1]=='bookmarks'
    answers=iter(('7','0'))
    with redirect_stdout(StringIO()):
        assert session(lambda _:next(answers),lambda m:None,lambda m,c:None,
                       lambda:None,lambda c=None:None,batch=lambda:events.append('batch'))==0
    assert events[-1]=='batch'
    print('PASS persistent inserter menu / same-scope apply / repeat / cancel / explicit exit / bookmark workflow')
