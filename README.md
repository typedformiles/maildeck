# Mail Deck

![Mail Deck showing six unread threads](screenshot.png)

Unread Gmail as an overlay on [Omarchy](https://omarchy.org), in the style of
Repo Deck and Claude Deck. Press a key and the unread threads in your inbox
appear as large rows. Deal with each one on the spot (archive it, move it to
To do, have it come back later, or send a short reply) and the deck goes away
again. Anything longer opens in Gmail.

It is meant to pair with batched delivery: a Google Apps Script holds new mail
under a Held label and releases it to the inbox at set times, so mail arrives
a few times a day rather than all day. The deck shows how much is waiting and
when the next batch lands, and can release it early.

**Status:** the deck works with Gmail. The Apps Script that releases batches
and brings reminders back is next; until then, reminded threads wait under
their label. `maildeck --demo` runs on made-up mail instead.

The deck follows the Omarchy theme live, and is as see-through as the theme
makes your terminals.

## Shortcuts

| Key             | Action                                  |
| --------------- | --------------------------------------- |
| `↑` `↓` / `J` `K` | Move between threads                  |
| `E` / `Space`   | Done: archive it                        |
| `T`             | To do                                   |
| `S`             | Remind: bring it back at a later batch  |
| `Enter`         | Reply (Enter sends, Shift+Enter for a new line) |
| `O`             | Open in Gmail                           |
| `Z`             | Undo                                    |
| `B`             | Release waiting mail now                |
| `R`             | Check for mail                          |
| `?`             | Show or hide the shortcuts              |
| `Q` / `Esc`     | Close the deck                          |

On a touchscreen, swipe a thread right for Done or left for To do, or tap it
and use the buttons along the bottom.

## Remind

Gmail's own snooze isn't available to other apps, so Remind labels the thread
with the time it should come back and takes it out of the inbox; the Apps
Script returns it at that batch. The choices follow the batch schedule: the
next batch, this evening, tomorrow, next week, or someday.

## Batches

Weekdays at 09:00, 13:00 and 16:30 unless `~/.config/maildeck/config.json`
says otherwise:

```json
{ "batches": ["09:00", "13:00", "16:30"], "days": [1, 2, 3, 4, 5] }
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

What each action does in Gmail:

| Action  | In Gmail                                                     |
| ------- | ------------------------------------------------------------ |
| Done    | Archived and marked read                                     |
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

MIT. The theme and translation classes follow Omacut and Monologue by David
Heinemeier Hansson.
