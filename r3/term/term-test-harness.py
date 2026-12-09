#!/usr/bin/env python3
"""
term-test-harness.py - runs r3/term/term-test.r3 inside a pseudo terminal.

The r3 program prints   @@WAIT <name> SEND <hex>  |  RESIZE <cols> <rows>  |  BURST <n>
and this script types those bytes / resizes the terminal, then collects the
"RESULT PASS|FAIL|SKIP|INFO name detail" lines.

  Linux / macOS : python3 r3/term/term-test-harness.py --vm ./r3lin --script r3/term/term-test.r3
  Windows       : pip install pywinpty
                  python r3/term/term-test-harness.py --vm r3.exe --script r3/term/term-test.r3

Extra checks done here (posix only): raw mode (no echo) and terminal restore on exit.
Exit code: 0 ok, 1 FAIL found with --strict, 3 the program did not finish.
"""
import argparse, os, re, sys, time, threading, queue, platform

ANSI = re.compile(
    r'\x1b\[[0-9;?<=>]*[ -/]*[@-~]|\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)|\x1b[()][A-Z0-9]|\x1b[=>78]')

IS_WIN = platform.system() == 'Windows'


class Term:
    """Minimal pty abstraction: .read() -> str|None(EOF), .write(str), .resize(cols, rows)"""

    def __init__(self, argv, cols, rows):
        self.q = queue.Queue()
        self.cols, self.rows = cols, rows
        self.exit_code = None
        self.last_error = ''
        if IS_WIN:
            from winpty import PtyProcess
            self.p = PtyProcess.spawn(argv, dimensions=(rows, cols))
            threading.Thread(target=self._pump_win, daemon=True).start()
        else:
            import pty, fcntl, termios, struct
            self._fcntl, self._termios, self._struct = fcntl, termios, struct
            self.pid, self.fd = pty.fork()
            if self.pid == 0:
                try:
                    os.execvp(argv[0], argv)
                finally:
                    os._exit(127)
            self.resize(cols, rows)
            threading.Thread(target=self._pump_posix, daemon=True).start()

    def _pump_win(self):
        try:
            while True:
                d = self.p.read(4096)
                if d == '':
                    if not self.p.isalive():
                        break
                    time.sleep(0.02)
                    continue
                self.q.put(d)
        except EOFError:
            pass
        except Exception as e:
            self.q.put('\n[harness read error: %r]\n' % (e,))
        self.q.put(None)

    def _pump_posix(self):
        while True:
            try:
                d = os.read(self.fd, 4096)
            except OSError:
                d = b''
            if not d:
                break
            self.q.put(d.decode('utf-8', 'replace'))
        self.q.put(None)

    def write(self, b):
        """b: bytes typed into the terminal. Returns False when the program is already gone."""
        try:
            if IS_WIN:
                self.p.write(b.decode('utf-8', 'replace'))   # ConPTY takes text (UTF-8)
            else:
                os.write(self.fd, b)
            return True
        except Exception as e:       # EOFError('Pty is closed'), OSError ...
            self.last_error = repr(e)
            return False

    def resize(self, cols, rows):
        self.cols, self.rows = cols, rows
        try:
            if IS_WIN:
                self.p.setwinsize(rows, cols)
            else:
                self._fcntl.ioctl(self.fd, self._termios.TIOCSWINSZ,
                                  self._struct.pack('HHHH', rows, cols, 0, 0))
            return True
        except Exception as e:
            self.last_error = repr(e)
            return False

    def termios_flags(self):
        if IS_WIN:
            return None
        try:
            return self._termios.tcgetattr(self.fd)[3]
        except Exception:
            return None

    def finish(self):
        if IS_WIN:
            try:
                self.p.wait()
                self.exit_code = self.p.exitstatus
            except Exception:
                pass
        else:
            try:
                _, st = os.waitpid(self.pid, 0)
                self.exit_code = os.waitstatus_to_exitcode(st)
            except Exception:
                pass

    def kill(self):
        try:
            if IS_WIN:
                self.p.terminate(force=True)
            else:
                os.kill(self.pid, 9)
        except Exception:
            pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--vm', required=True, help='r3 executable (./r3lin, ./r3mac, r3.exe)')
    ap.add_argument('--script', default='r3/term/term-test.r3')
    ap.add_argument('--report', default='term-test-harness-report.txt')
    ap.add_argument('--cols', type=int, default=100)
    ap.add_argument('--rows', type=int, default=30)
    ap.add_argument('--timeout', type=int, default=240)
    ap.add_argument('--strict', action='store_true', help='exit 1 if any test FAILs')
    ap.add_argument('--no-input', action='store_true',
                    help='skip the keyboard, mouse and resize tests (only output/clock/files tests run)')
    a = ap.parse_args()
    if os.path.exists(a.vm):
        a.vm = os.path.abspath(a.vm)

    auto_flag = 'term-test.auto'
    open(auto_flag, 'w').write('1')
    noinput_flag = 'term-test.noinput'
    if a.no_input:
        open(noinput_flag, 'w').write('1')
    results, log, harness_res = [], [], []
    raw_before = None
    t = Term([a.vm, a.script], a.cols, a.rows)
    t0 = time.time()
    buf = ''
    done = False
    started = False
    echo_watch = None          # (name, text_after_marker)
    n_unsent = 0
    crash = ''
    answered, seen_res = set(), set()   # ConPTY repaints the screen: never answer or count a line twice
    plain_all = ''

    def hres(status, name, detail=''):
        harness_res.append((status, name, detail))

    try:
      try:
        while time.time() - t0 < a.timeout:
            try:
                d = t.q.get(timeout=0.2)
            except queue.Empty:
                continue
            if d is None:
                break
            plain = ANSI.sub('', d).replace('\r', '')
            plain_all += plain
            if echo_watch is not None:
                echo_watch[1].append(plain)
            buf += plain
            while '\n' in buf:
                line, buf = buf.split('\n', 1)
                line = line.rstrip()
                if not line:
                    continue
                log.append(line)
                if line.startswith('@@START'):
                    started = True
                    raw_before = t.termios_flags()
                elif line.startswith('@@WAIT '):
                    parts = line.split()
                    name, action = parts[1], parts[2]
                    if name in answered:
                        continue
                    answered.add(name)
                    time.sleep(0.15)
                    if action == 'SEND':
                        hexs = parts[3] if len(parts) > 3 else ''
                        data = bytes.fromhex(hexs)
                        if name == 'noecho':
                            echo_watch = (name, [])
                        sent = t.write(data)
                    elif action == 'BURST':
                        sent = t.write(b'a\x1b[A\xc3\xa9' * int(parts[3]))
                    elif action == 'RESIZE':
                        sent = t.resize(int(parts[3]), int(parts[4]))
                    else:
                        sent = True
                    if not sent:
                        n_unsent += 1
                        if n_unsent == 1:
                            hres('FAIL', 'harness/send-' + name,
                                 'could not send input, the program had already ended (%s)' % t.last_error)
                elif line.startswith('RESULT '):
                    p = line.split(None, 3)
                    if len(p) < 3 or p[2] in seen_res:
                        continue
                    seen_res.add(p[2])
                    results.append((p[1], p[2], p[3] if len(p) > 3 else ''))
                    if echo_watch is not None and p[2] == 'noecho':
                        seen = ''.join(echo_watch[1])
                        # the typed char was Z (5A); program output never contains a capital Z
                        if 'Z' in seen:
                            hres('FAIL', 'harness/noecho', 'typed char was echoed by the terminal')
                        else:
                            hres('PASS', 'harness/noecho')
                        echo_watch = None
                elif line.startswith('@@DONE'):
                    done = True
            if done:
                break
      except Exception as e:
        import traceback
        crash = traceback.format_exc()
    finally:
        if not done:
            t.kill()
        flags_after = None
        if done:
            time.sleep(0.3)
            flags_after = t.termios_flags()
        t.finish()
        for fl in (auto_flag, noinput_flag):
            try:
                os.remove(fl)
            except OSError:
                pass

    # restore check (posix): ICANON ($100 linux/$100 mac) and ECHO ($8) must be back
    if not IS_WIN and done:
        if flags_after is None:
            hres('SKIP', 'harness/termios-restored', 'could not read termios after exit')
        else:
            import termios
            need = termios.ICANON | termios.ECHO
            if flags_after & need == need:
                hres('PASS', 'harness/termios-restored')
            else:
                hres('FAIL', 'harness/termios-restored',
                     'lflag=%#x: ICANON/ECHO not restored after .free' % flags_after)
    if not IS_WIN and raw_before is not None:
        import termios
        if raw_before & (termios.ICANON | termios.ECHO):
            hres('FAIL', 'harness/raw-mode', 'ICANON/ECHO still on while the program runs')
        else:
            hres('PASS', 'harness/raw-mode')

    # the size the program saw must be the size of the pseudo terminal
    for r in results:
        if r[0] == 'INFO' and r[1] == 'size':
            m = re.search(r'cols=(\d+) rows=(\d+)', r[2])
            if m:
                c, rw = int(m.group(1)), int(m.group(2))
                if (c, rw) == (a.cols, a.rows):
                    hres('PASS', 'harness/size-matches')
                else:
                    hres('FAIL', 'harness/size-matches',
                         'terminal is %dx%d but the program reports cols=%d rows=%d' % (a.cols, a.rows, c, rw))

    allres = results + harness_res
    npass = sum(1 for r in allres if r[0] == 'PASS')
    nfail = sum(1 for r in allres if r[0] == 'FAIL')
    nskip = sum(1 for r in allres if r[0] == 'SKIP')

    lines = ['# term-test report', '',
             'platform: %s %s' % (platform.system(), platform.machine()),
             'vm: %s   script: %s' % (a.vm, a.script),
             'finished: %s   exit code of vm: %s' % (done, t.exit_code),
             'pass=%d fail=%d skip=%d' % (npass, nfail, nskip), '']
    for st in ('FAIL', 'SKIP', 'INFO', 'PASS'):
        for r in allres:
            if r[0] == st:
                lines.append('%-5s %-34s %s' % r)
    if crash:
        lines += ['', 'harness error:', ''] + crash.splitlines()
    if n_unsent:
        lines += ['', 'input could not be sent %d time(s): the program ended before the harness answered its @@WAIT markers' % n_unsent]
    if not done or n_unsent:
        lines += ['', 'Last output of the program:', ''] + log[-40:]
        if os.path.exists('error.log'):
            lines += ['', 'error.log (compile error):', ''] + open('error.log', errors='replace').read().splitlines()[:12]
    text = '\n'.join(lines) + '\n'
    open(a.report, 'w', encoding='utf-8').write(text)
    print(text)

    summ = os.environ.get('GITHUB_STEP_SUMMARY')
    if summ:
        with open(summ, 'a', encoding='utf-8') as f:
            f.write('### term-test on %s\n\n' % platform.system())
            f.write('pass=%d fail=%d skip=%d finished=%s\n\n' % (npass, nfail, nskip, done))
            f.write('| status | test | detail |\n|---|---|---|\n')
            for st in ('FAIL', 'SKIP', 'INFO', 'PASS'):
                for r in allres:
                    if r[0] == st:
                        f.write('| %s | %s | %s |\n' % (r[0], r[1], r[2].replace('|', '/')))
            f.write('\n')

    if not done:
        sys.exit(3)
    if a.strict and nfail:
        sys.exit(1)


if __name__ == '__main__':
    main()
