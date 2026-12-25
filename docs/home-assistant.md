# Home Assistant

**Status: intended, not validated.** No Home Assistant instance has been connected to the current firmware. This page is based on reading the source of Home Assistant (`dev`) and `python-otbr-api` (`main`) on 25 December 2026.

## Intended setup

- Home Assistant and every border router share one operational dataset.
- Home Assistant manages automation and Matter. The border routers run on their own and keep Thread working if it is unavailable.
- Matter devices reach the network through any border router in range.

## Interfaces

| Home Assistant uses | ThreadHive |
| --- | --- |
| `GET /node/ba-id`, `GET /node/ext-address` | Present |
| `GET /node/dataset/active` as text | Present |
| `PUT /node/state` | Present |
| `PUT /node/dataset/active` as text | Present; validated and recoverable |
| `DELETE /node` (create a network) | Present |
| `GET /api/actions` (format probe) | Absent; returns 404, which selects the older format |
| `GET /.well-known/thread/br-rest` | Absent |
| Channel change (needs REST API 0.6.0) | Not supported |

## Expected from the source

- Adding the OpenThread Border Router integration by entering the router's URL should work, as should reading credentials and using the preferred network.
- Automatic discovery of that integration depends on Home Assistant's own add-on, so it does not apply.
- First boot creates a network, which Home Assistant would adopt at setup. Moving to its preferred network is a separate step in its Thread settings.

## Next

1. Try the manual setup with a synthetic network.
2. Commission a Matter device through ThreadHive.
3. Protect the management API. Home Assistant's client sends no credentials, so this needs a design decision, such as an address allow-list.
