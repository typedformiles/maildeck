# Mail Deck

![Pressing Super+Shift+E on an empty Omarchy workspace opens Mail Deck over the desktop; the arrow keys move through six unread threads, Space opens one, and Esc closes the deck](demo.gif)

Unread Gmail as an overlay on [Omarchy](https://omarchy.org), in the style of
Repo Deck and Claude Deck. Press a key and the unread threads in your inbox
appear as large rows. Read one where it is if the subject isn't enough,
then deal with it on the spot (archive it, mark it read, move it to
To do, have it come back later, or send a short reply) and the deck goes away
again. Anything longer opens in Gmail.

Nothing runs on Google's side: the deck is the only part, and it does its work
when you open it. `maildeck --demo` runs on made-up mail instead.

The deck follows the Omarchy theme live, and is as see-through as the theme
makes your terminals.

## Shortcuts

![Mail Deck open over an empty Omarchy workspace, showing six unread threads](screenshot.png)

| Key             | Action                                  |
| --------------- | --------------------------------------- |
| `↑` `↓` / `J` `K` | Move between threads                  |
| `Space`         | Read it here, or back to the list       |
| `A`             | Archive                                 |
| `R`             | Mark as read: keep it in the inbox      |
| `T`             | To do                                   |
| `S`             | Remind: bring it back later             |
| `Enter`         | Reply (Enter sends, Shift+Enter for a new line) |
| `O`             | Open in Gmail                           |
| `Z`             | Undo                                    |
| `Ctrl+R` / `F5` | Check for mail                          |
| `?`             | Show or hide the shortcuts              |
| `Q` / `Esc`     | Close the deck                          |

On a touchscreen, swipe a thread right to archive it or left for To do, or tap it
and use the buttons along the bottom.

## Reading

![Mail Deck open over an empty Omarchy workspace, showing a message as plain text](screenshot-reading.png)

`Space` shows the selected thread's messages in place of the list, newest
first, as plain text: no images, formatting or attachments, and the quoted
history under each reply left out. `↑` `↓` and `PgUp` `PgDn` scroll, `J` `K`
move on to the next thread, and any action works as it does from the list,
then puts the list back. Reading a thread here leaves it unread in Gmail;
`R` marks it read. Anything that needs the full message opens in Gmail with `O`.

## Remind

![Mail Deck open over an empty Omarchy workspace, offering to bring a thread back later today, this evening, tomorrow, next week or someday](screenshot-remind.png)

Gmail's own snooze isn't available to other apps, so Remind labels the thread
with the time it should come back (`Mail Deck/Remind/2026-12-02 1300`) and
takes it out of the inbox. Each time the deck opens, it puts every thread
whose time has passed back in the inbox, unread, and deletes the label. So a
reminder comes back the next time you open the deck, not to the minute, and
Gmail elsewhere won't show it until then. Someday never comes back on its own.

The choices are later today, this evening, tomorrow, next week, or someday,
at weekdays' 09:00, 13:00 and 16:30 unless `~/.config/maildeck/config.json`
says otherwise:

```json
{ "remindTimes": ["09:00", "13:00", "16:30"], "remindDays": [1, 2, 3, 4, 5] }
```

## Behaviour

- A change shows at once and reaches Gmail in the background. If it fails,
  the thread comes back with the reason.
- `Z` undoes changes newest first while the deck is open. A reply waits five
  seconds before it is sent, so it can be undone too.
- The deck closes when it loses focus, unless a reply is half written, and
  when you open a thread in Gmail. Closing sends any reply still waiting, and
  the app stays running, windowless, until every change has reached Gmail.
- `maildeck --stay` keeps it open.

## Connecting Gmail

The deck signs in with a Google Cloud "Desktop app" OAuth client of your own.
Download its JSON to `~/.config/maildeck/client_secret.json`, with the Gmail
API enabled on the project. The first time the deck opens it offers Connect
Gmail: Google asks in the browser, answers on a port on this machine, and the
refresh token is kept in the desktop keyring (`secret-tool`). It asks for
`gmail.modify`: read, label, archive and send, never delete.

Sign-in doesn't use PKCE. It listens only on 127.0.0.1 and checks a random
state on Google's answer, but PKCE, which Google recommends for desktop apps,
would also stop another program on this machine that caught that answer from
using it.

### If it asks you to connect again every week

While the project's OAuth consent screen is External and its publishing status
is Testing, only the accounts listed under Test users can sign in, and Google
stops the refresh token working after 7 days. Add your own address as a test
user, and expect Connect Gmail to come back weekly. To stop that, set the
publishing status to In production: Google then shows an "unverified app"
warning at sign-in, because `gmail.modify` is a restricted scope, which you
can click through for your own client. On a Google Workspace account, an
Internal consent screen has neither the expiry nor the warning.

What each action does in Gmail:

| Action  | In Gmail                                                     |
| ------- | ------------------------------------------------------------ |
| Archive | Archived and marked read                                     |
| Mark as read | Marked read, left in the inbox                          |
| To do   | Labelled `Mail Deck/To do`, out of the inbox, left unread    |
| Remind  | Labelled `Mail Deck/Remind/<date time>`, out of the inbox    |
| Reply   | Sent to everyone on the thread, in the thread, then archived |
| Undo    | Back in the inbox, unread, without the deck's labels         |

A reply is plain text, without your Gmail signature or the quoted message.

## Build and install

```sh
bin/build                                   # cmake into build/
bin/test                                    # Qt Test, offscreen
cmake --install build --prefix ~/.local     # adds Mail Deck to the app launcher
```

Bind it to a key and float it in `~/.config/hypr/`:

```lua
-- bindings.lua
o.rebind("SUPER + SHIFT + E", "Mail Deck", { launch = "maildeck" })

-- hyprland.lua
o.window("^maildeck$", { float = true, center = true, size = { 860, 760 } })
```

## License

MIT. The starter files come from the Omarchy app templates, and the theme and
translation classes follow Omacut and Monologue, by David Heinemeier Hansson,
under the same licence.
