#!/usr/bin/env python3
"""Compares `arken-fmt-msg-msg_tests --dump` with extract-msg for every .msg file given (files or
directories). Development aid, not part of the test suite. Usage: python3 -I msg_oracle.py EXE PATH..."""
import datetime, email.header, hashlib, json, pathlib, re, subprocess, sys, tempfile
import extract_msg
from extract_msg.enums import AttachmentType

def tokens(text):
    return re.sub(r'[\s\x00-\x1f\x7f]+', ' ', text or '').strip()

def compare(exe, path):
    notes = []
    with tempfile.TemporaryDirectory() as out:
        run = subprocess.run([exe, '--dump', str(path), out], capture_output=True, timeout=120)
        if run.returncode:
            return 'CRASH', [run.stderr.decode(errors='replace')[-300:]]
        got = json.loads(run.stdout.decode('utf-8'))
        files = {name: (pathlib.Path(out) / str(i)).read_bytes() for i, name in enumerate(got['entries'])}
        errors = (got['document_error'], got['archive_error'])
        try:
            want = extract_msg.openMsg(str(path), delayAttachments=False, errorBehavior=extract_msg.enums.ErrorBehavior.SUPPRESS_ALL)
            subject, body, attachments = want.subject, want.body, want.attachments
        except Exception as error:
            return 'oracle-failed', [f'oracle {type(error).__name__}: {error}', f'ours {errors}']
        if any(errors):
            return 'rejected', [str(errors)]
        if tokens(subject) != tokens(got['subject']):
            notes.append(f"subject {subject!r} != {got['subject']!r}")
        plain = want.getStringStream('__substg1.0_1000')
        if got['report']['body_source'] == 'plain':
            if (plain or '').rstrip('\0').encode('utf-8', 'replace') != files['body.txt']:
                notes.append(f"body {plain!r:.200} != {files['body.txt'][:200]!r}")
        elif got['report']['body_source'] == 'none' and (tokens(plain) or want.htmlBody):
            notes.append('oracle has a body')
        if want.rtfBody and files.get('body.rtf') != want.rtfBody:
            notes.append('rtf differs')
        stored = want.getStream('__substg1.0_10130102')
        if stored and files.get('body.html') != stored:
            notes.append('html differs')
        date = want.props.getValue('00390040')
        if isinstance(date, datetime.datetime) and date.year < 4500:
            text = date.astimezone(datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')
            if text != got['header'].get('Date'):
                notes.append(f"date {text} != {got['header'].get('Date')}")
        for kind, row in ((1, 'To'), (2, 'Cc'), (3, 'Bcc')):
            for who in want.recipients:
                if who.type == kind and who.smtpAddress and who.smtpAddress not in got['header'].get(row, ''):
                    notes.append(f'{row} lacks {who.smtpAddress}: {got["header"].get(row, "")[:100]}')
        content = [hashlib.sha256(data).hexdigest() for name, data in files.items()]
        for item in attachments:
            if item.type is AttachmentType.DATA:
                if hashlib.sha256(item.data or b'').hexdigest() not in content:
                    notes.append(f'attachment {item.longFilename!r} missing')
            elif item.type is AttachmentType.MSG:
                found = False
                for name, data in files.items():
                    if name.endswith('.msg'):
                        try:
                            inner = extract_msg.openMsg(data)
                            found = found or (inner.subject == item.data.subject and inner.body == item.data.body
                                              and len(inner.attachments) == len(item.data.attachments))
                        except Exception as error:
                            notes.append(f'{name}: oracle cannot open it: {error!r}')
                if not found:
                    notes.append('embedded message missing')
            else:
                notes.append(f'attachment type {item.type}')
        if len(attachments) != int(got['report']['attachments']):
            notes.append(f"attachments {len(attachments)} != {got['report']['attachments']}")
    return ('same' if not notes else 'differs'), notes

def main():
    exe, totals, seen = sys.argv[1], {}, set()
    paths = [p for a in sys.argv[2:] for p in (sorted(pathlib.Path(a).rglob('*.msg')) if pathlib.Path(a).is_dir() else [pathlib.Path(a)])]
    for path in paths:
        digest = hashlib.sha256(path.read_bytes()).digest()
        if digest in seen:
            continue
        seen.add(digest)
        state, notes = compare(exe, path)
        totals[state] = totals.get(state, 0) + 1
        if state != 'same':
            print(f'{state}: {path.name}')
            for note in notes:
                print('   ', note)
    print(totals)

main()
