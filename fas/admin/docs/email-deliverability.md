# Getting the sign-in codes delivered: SPF, DKIM and DMARC

The admin login's second step is an 8-digit code sent with PHP `mail()`.
If the code lands in spam, or is refused, nobody can log in. Mail from
shared hosting is often treated with suspicion, so set up the three DNS
records below for the domain in `mail_from`. Allow an hour for DNS to
spread before you test.

Throughout, the FAS runs on **example.org**, sends as
**fas@example.org**, and is hosted at a cPanel host whose mail server is
**server123.examplehost.net** (203.0.113.25).

## 1. Use your own domain, and a real mailbox

In `private/config.php`:

```php
'mail_from' => 'fas@example.org',
'mail_from_name' => 'Harbour Wi-Fi FAS',
'mail_envelope_from' => 'fas@example.org',
```

- The From domain must be one you control in DNS. Never use a gmail.com
  or outlook.com From address: those domains' DMARC policies make
  receivers reject your mail.
- Create the mailbox `fas@example.org` (cPanel > Email Accounts) so
  bounces have somewhere to go and the address is not rejected as
  unknown.
- `mail_envelope_from` sets the envelope sender (Return-Path) with
  `mail()`'s `-f` argument. Without it, many hosts send as
  `cpaneluser@server123.examplehost.net`, which breaks SPF alignment
  (below). If your host refuses `-f` (mail() then returns false), leave
  it empty and ask the host to set the envelope sender for you.

## 2. SPF: which servers may send for the domain

One TXT record at the domain itself. Only **one** SPF record may exist;
merge if there is one already.

```
example.org.  3600  IN  TXT  "v=spf1 +a +mx +ip4:203.0.113.25 include:spf.examplehost.net ~all"
```

- `+a +mx`: the web server and the mail server of the domain.
- `ip4:` the address your host sends from (find it in the headers of a
  test message, the first `Received:` line, or ask the host).
- `include:` the host's own SPF, if they publish one (cPanel hosts often
  do; it is shown in cPanel > Email Deliverability).
- End with `~all` (soft fail) while testing, then `-all` when all your
  legitimate mail passes.
- At most 10 DNS lookups in total (each `include`, `a`, `mx` counts).

## 3. DKIM: a signature on every message

DKIM is a key pair: the mail server signs, DNS holds the public key.

**On cPanel:** cPanel > Email > **Email Deliverability**. It shows the
domain's DKIM and SPF state and a **Manage** button. If cPanel runs your
DNS, "Install the suggested record" does it. If your DNS is elsewhere
(eg Cloudflare), copy the suggested record:

```
default._domainkey.example.org.  3600  IN  TXT  ( "v=DKIM1; k=rsa; "
    "p=MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAv3...IDAQAB" )
```

- The selector here is `default` (cPanel's usual one). The DKIM-Signature
  header of a sent message shows yours as `s=`.
- Long keys are split into several quoted strings in one record; most DNS
  panels do that for you. Paste the `p=` value without spaces.
- Mail sent with PHP `mail()` on cPanel goes through the local Exim,
  which signs it when DKIM is enabled for the From domain.
- Other hosts: look for "DKIM" or "Authentication" in the mail settings,
  or ask support to enable DKIM signing for local `mail()`.

## 4. DMARC: tell receivers what to do, and get reports

```
_dmarc.example.org.  3600  IN  TXT  "v=DMARC1; p=none; rua=mailto:dmarc@example.org; adkim=r; aspf=r; fo=1"
```

- Start with `p=none` (monitor only). Read the reports for a couple of
  weeks, then move to `p=quarantine`, and to `p=reject` when everything
  legitimate passes.
- `rua=` gets daily aggregate reports (XML). A free report reader helps.
  Reports to another domain need that domain's permission record.
- `adkim=r; aspf=r` (relaxed) lets `mail.example.org` align with
  `example.org`.

## 5. Alignment: what DMARC actually checks

DMARC passes if **SPF or DKIM passes and is aligned** with the From
domain:

| Check | Passes when | Aligned when |
|---|---|---|
| SPF | the sending server is in the SPF of the **envelope sender** (Return-Path) domain | the Return-Path domain equals (relaxed: shares the organisational domain with) the From domain |
| DKIM | the signature verifies with the key in DNS | the signature's `d=` domain equals (relaxed: shares) the From domain |

Typical shared-hosting failure: From `fas@example.org`, but Return-Path
`cpaneluser@server123.examplehost.net` and DKIM `d=examplehost.net`. SPF
and DKIM both "pass", for the wrong domain, so DMARC fails. Fix with
`mail_envelope_from` (SPF alignment) and DKIM for example.org (DKIM
alignment). Aim for both.

## 6. Other things that matter

- **Reverse DNS (PTR)** of the sending address should name a host whose
  forward DNS points back. Shared hosts handle this; check with
  `dig -x 203.0.113.25`.
- **No URL in the message.** The sign-in email holds only the code, the
  time and the address that asked: nothing for a spam filter to dislike,
  and nothing to phish with.
- **Do not send from a domain with `p=reject` that you have not set up.**
- **Cloudflare**: mail records (MX, the mail host's A record) must be
  "DNS only" (grey cloud), not proxied.
- **Rate**: the app sends one email per correct password, so volume is
  tiny.

## 7. Testing

1. Send yourself a sign-in code (log in) at Gmail or Outlook, open the
   message and view the original/source:
   - Gmail "Show original" shows `SPF: PASS`, `DKIM: PASS`, `DMARC: PASS`.
   - Look for `Authentication-Results:` with `spf=pass`,
     `dkim=pass header.d=example.org`, `dmarc=pass`.
2. Check the records from a shell:
   ```
   dig +short TXT example.org
   dig +short TXT default._domainkey.example.org
   dig +short TXT _dmarc.example.org
   ```
3. Mail tester services (eg mail-tester.com) give a score and point at
   problems: set the admin's `email` in `credentials.php` to their test
   address for one login, then put it back.
4. cPanel > Email Deliverability shows "Valid" for DKIM and SPF when the
   records are right. cPanel > Track Delivery shows what happened to each
   message.
5. If `mail()` itself fails, the Self-check page says so, and the login
   page says "The sign-in code could not be sent"; the host's mail log
   (or support) has the reason.

## 8. If mail cannot be made to work

The emailed code is **required**: there is no setting to switch it off
(Rob's decision). A host where `mail()` does not work, or where its mail
cannot be made to reach your inbox, is **the wrong kind of hosting for
this FAS**: move it to a host whose mail works (most cPanel hosts do once
SPF, DKIM and DMARC are set up as above). Do not weaken the login to
work around a host.
