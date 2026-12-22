# Audio mute by CAT command (RRM)

In program mode 20 (Kenwood CAT controller), a CAT controller such as ARCI can mute the RTP audio stream with an
OpenRRC command on COM0 of the control unit. There is no setting to turn on.

| Command | Action |
| --- | --- |
| `RRM1;` | Mute the audio stream in both directions. |
| `RRM0;` | Release the mute. |
| `RRM;` | Query the state. |

Each valid command is answered with `RRMxy;`:

- `x` is 1 while the mute is active.
- `y` is 1 while the audio stream is off for any reason.

`RRM01;` therefore means that the mute is released, but the **Audio stream** setting of the radio unit still keeps the
audio off.

## Requirements

Both units must run an OpenRRC version with this command, in mode 20. The units do not check this: a radio unit without
the command passes `RRM` frames on to the radio.

## Behaviour

- The control unit sends the command over the CAT link. The radio unit carries it out on its own RTP stream, answers it,
  and never passes it to the radio.
- The mute is never saved, and it applies to the current call only. Each new call starts without it, whoever calls, so a
  controller that needs the mute sends `RRM1;` again after it reconnects.
- It is independent of the **Audio stream** setting (web page and console). Either one keeps the audio off.
- While muted, received audio is dropped and sent audio is silence. RTP keep-alives and PTT continue. Audio already in
  the receive buffer may still play after the mute starts.
- There is no answer while the link is down. Malformed and oversized `RRM` frames are dropped without an answer.
