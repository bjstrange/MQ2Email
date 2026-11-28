# MQ2Email

MQ2Email is a MacroQuest plugin that sends email notifications directly from EverQuest through an SMTP relay. It is designed for automated alerts from macros, Lua scripts, and other MacroQuest tools.

## Features

- Send email to a configured default recipient or a specified address.
- Configure SMTP settings through `MQ2Email.ini`.
- Send messages on a background thread without blocking normal game processing during the SMTP transaction.
- Reload configuration without unloading the plugin.
- Display SMTP acceptance or error messages in the MacroQuest console.
- Uses Windows Winsock2 with no third-party SMTP libraries.

## Installation

1. Build `MQ2Email.cpp` using a compatible MacroQuest plugin project.
2. Copy `MQ2Email.dll` into your MacroQuest plugin directory.
3. Copy `MQ2Email.ini.example` to `MQ2Email.ini` in your MacroQuest configuration directory.
4. Configure your SMTP relay and email addresses.
5. Load the plugin:

```text
/plugin MQ2Email
```

## Configuration

Example `MQ2Email.ini`:

```ini
[SMTP]
Server=smtp.example.com
Port=25
From=everquest@example.com
To=recipient@example.com
Helo=localhost
Timeout=10
```

| Setting | Description |
| --- | --- |
| Server | SMTP relay hostname or IP address. |
| Port | SMTP port. Defaults to 25. |
| From | Sender email address. |
| To | Default recipient email address. |
| Helo | Hostname supplied in the SMTP EHLO command. Defaults to localhost. |
| Timeout | SMTP transaction timeout in seconds. Defaults to 10; limited to 1–60 seconds. |

The relay must permit unauthenticated SMTP connections from the computer running MacroQuest. Use a restricted relay on a trusted network. SMTP authentication and TLS are not supported.

## Commands

| Command | Description |
| --- | --- |
| `/email send "Subject" "Message"` | Send email to the configured default recipient. |
| `/email sendto address "Subject" "Message"` | Send email to a specified recipient. |
| `/email test` | Send a test message to the default recipient. |
| `/email reload` | Reload SMTP configuration from the INI file. |
| `/email status` | Display SMTP settings and current sending status. |
| `/email help` | Display available commands. |

## Examples

Send a notification:

```text
/email send "EverQuest Alert" "Character needs attention."
```

Send to a different recipient:

```text
/email sendto admin@example.com "Alert" "Check the game client."
```

Send a notification from a MacroQuest macro:

```text
/email send "Character Alert" "${Me.CleanName} needs attention."
```

Send a notification from Lua:

```lua
local mq = require('mq')
mq.cmdf('/email send "Character Alert" "%s needs attention."', mq.TLO.Me.CleanName())
```

### TriuneAutoCombat integration

MQ2Email can be used with TriuneAutoCombat's optional stuck-puller notification feature. Load and configure MQ2Email before enabling email notifications in Triune.

Example command:

```text
/email send "Stuck" "${Me.CleanName} is stuck"
```

## Building from source

- Compatible MacroQuest source and plugin project template.
- Visual Studio with C++17 support.
- Windows SDK and Winsock2.
- Target architecture matching your MacroQuest build (Win32/x86 for older emulator clients, where applicable).

The source links `Ws2_32.lib` through a compiler pragma.

## Troubleshooting

Run `/email status` to verify the loaded configuration, then `/email test` to check SMTP connectivity.

If sending fails, verify the relay hostname, port, firewall rules, sender and recipient addresses, and relay permissions. After changing the INI file, run `/email reload`.

The plugin reports `Message accepted by SMTP server.` when the relay accepts a message. This does not guarantee final delivery to the recipient's mailbox.

## Limitations

- Plain SMTP only; no SMTP AUTH, STARTTLS, or implicit TLS.
- ASCII text messages only; no attachments.
- One message at a time. Additional requests while busy are rejected rather than queued.
- DNS resolution may exceed the configured SMTP transaction timeout and may delay plugin unloading.

## Version

Current source version: **1.1**.

The supplied source has not been independently compiled or tested against an SMTP relay as part of this documentation update.
