# Atlantic Tatou Pilotage Intelligent Connecté
<!-- doxygen-label: dev_atlantic_tatou -->

An electric radiator sold by Atlantic. One owner's radiator handed its key to a hub with an SX1262
radio, and the hub found two heaters with it. **It is not reliable yet:** the owner's next try
got nothing, and the cause is not known. No command to a radiator has
been reported, so control is still open. The owner's SX1276 board never got an answer.

## What works

| Capability | Status |
|---|---|
| Getting the radiator's key with Discover & Pair, SX1262 board | 📣 Reported in two sessions with one radiator, with the settings below; a later try got nothing |
| Getting the key with [`pull_key`](../configuration/actions.md#pull_key), SX1262 board | 📣 Reported once, on the first try |
| Getting the key on an SX1276 board (a Heltec V2 clone) | ❌ No answer, with `radio_type: sx1276` and with `sx1276_software` |
| Control: target temperature, mode | Not reported yet |

## What you need

- A board with an SX1262 radio. An LR1121 is not tried.
- The Expert menu of the radiator. Under **Connectivité** it offers **Envoyer la clé** (send key),
  **Recevoir la clé** (receive key), **Autoriser association** (accept connection) and a reset of the
  connections.

## Pairing a Tatou

1. **Set the four lines** that the successful runs used, and flash. A radiator that sends its key acts
   as a remote controller, and `0x00FFFB` addresses that class. Which of the lines are needed is not
   known.

```yaml
home_io_control:
  tuning:
    pairing_discovery_destination: "0x00FFFB"
    pairing_key_transfer: pull
    pairing_discovery_send_channels: all
    pairing_discovery_listen_channels: all
```

2. **Give all your Tatou radiators one key.** Put the first on **Envoyer la clé** and the second on
   **Recevoir la clé**, without the hub. The radiators then share the first one's key.
3. **Open Envoyer la clé on the first radiator again and press Discover & Pair.** Press it again
   while the menu is open if nothing answers, or if the hub gets a key but prints no `climate:` block.
   In one session the first press found nothing and one three minutes later paired. In another the
   first press brought the key and no heater, and a second one 90 seconds later found a heater.
4. **Paste the printed `climate:` blocks**, one for each heater that holds the key, put the key into
   `secrets.yaml` and reflash. If a heater is missing, press **Scan Paired Devices**.

If the radiators do not answer each other in step 2, reset their connections in the menu and repeat
it. In the reported case the hub got an answer only after such a reset.

## Limits

- **A reset of the connections gives the radiator a new address.** A block printed before the reset
  is useless afterwards: pair the radiator again.
- **The other menu entries give no key.** Connexion → Connexion, the entry that works on an
  [AGILIA IO](atlantic-agilia-io.md), and Autoriser association stay silent. On Connexion → Jumelage
  and on Recevoir la clé the radiator searches for a controller itself, and no key follows. These were
  tried on the SX1276 board only.
- **Other heaters of the group are different.** An Atlantic Adelis in the same home paired from
  Connexion → Connexion: see
  [Pairing an Atlantic, Thermor or Sauter heater](../pairing-heaters.md).

## Help confirm this product

If you own a Tatou, these answers help in
[issue #199](https://github.com/laberning/home_io_control/issues/199):

- The DEBUG log of a run on an SX1262 board, whether it pairs or not.
- Whether the radiator follows a target temperature and a mode set in Home Assistant.
- Whether it pairs with fewer than the four settings.

## Evidence

Issue #199: two radiators, first on an SX1276 board and then on an SX1262 board. With the SX1262 board
the key arrived 14 ms after the hub's request, and the radiator proved it. Later that day the same
radiator, reset once more, left nine requests from the SX1276 board unanswered and answered the SX1262 board's search
8 seconds later, with no reset in between. The SX1276 board overheard
that run and the next one. In the first, only the radiator's remote-control address answered the scan
under the new key; in the second, 90 seconds later, a heater answered it. The owner then planned to reset
all heaters and pair them afresh, and reported that nothing connects anymore. That report has no log
and does not name the board.

## See also

- [Pairing an Atlantic, Thermor or Sauter heater](../pairing-heaters.md): the route for the other heaters
- [Key extraction](../key-extraction.md)
- [Supported devices](../supported-devices.md)
