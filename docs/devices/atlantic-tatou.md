# Atlantic Tatou Pilotage Intelligent Connecté
<!-- doxygen-label: dev_atlantic_tatou -->

An electric radiator sold by Atlantic. **It does not work with the hub yet:** no route has produced
its key, on two radiators and an SX1276 board. This page says what was tried, so that you do not
repeat it, and what is still open.

## What works

| Capability | Status |
|---|---|
| Getting the radiator's key | ❌ No route has produced it |
| Control | ❌ Not possible without the key |

## What was tried

The radiator's menus offer these entries: **Connexion** → **Connexion** and **Connexion** →
**Jumelage**, and in the Expert menu under **Connectivité**: **Envoyer la clé** (send key),
**Recevoir la clé** (receive key), **Autoriser association** (accept connection) and a reset of the
connections.

| Menu entry on the radiator | On the hub | Result |
|---|---|---|
| Connexion → Connexion, the entry that works on an [AGILIA IO](atlantic-agilia-io.md) | Discover & Pair | Nothing heard |
| Connexion → Connexion | Recover System Key | Nothing heard |
| Connexion → Jumelage | Recover System Key | The radiator searches for a controller. The hub answered as one, and no key followed |
| Envoyer la clé | Recover System Key | Nothing heard |
| Envoyer la clé | Discover & Pair | Nothing heard |
| Recevoir la clé | Discover & Pair | The radiator searches for a controller itself; both search and neither answers |
| Recevoir la clé | Recover System Key | The hub answered the radiator's search; nothing followed |
| Autoriser association | Discover & Pair | Nothing heard |

Two Tatou radiators do exchange a key with each other: one on Envoyer la clé answers the search of
the other within a second, also right after a reset of both. The hub's search gets no answer in the
same situation.

## Limits

- **A reset of the connections does not help**, and it gives the radiator a new address.
- **Other heaters of the group are different.** An Atlantic Adelis in the same home paired from
  Connexion → Connexion: see
  [Pairing an Atlantic, Thermor or Sauter heater](../pairing-heaters.md).

## Help confirm this product

One test is open: the [`pull_key`](../configuration/actions.md#pull_key) action, called with the
radiator's address while the radiator shows Envoyer la clé. It asks that one radiator for its key
and sends no search. The radiator's address is the `src=` of its search frames in the log while it
shows Recevoir la clé. If you own a Tatou, the log of that test is welcome in
[issue #199](https://github.com/laberning/home_io_control/issues/199).

## Evidence

Issue #199: two radiators, an SX1276 board.

## See also

- [Pairing an Atlantic, Thermor or Sauter heater](../pairing-heaters.md): the route for the heaters that work
- [Key extraction](../key-extraction.md)
- [Supported devices](../supported-devices.md)
