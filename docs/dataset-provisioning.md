# Dataset provisioning

A Thread *operational dataset* holds the network's identity and keys. Losing it, or overwriting it with an incomplete one, cuts the border router off from its network. ThreadHive treats a change of the active dataset as a transaction. The design is in [architecture](ARCHITECTURE.md#dataset-transactions).

> [!WARNING]
> Management has no authentication or encryption. `GET /node/dataset/*` returns full credentials, and stored datasets are not encrypted. Use a trusted, isolated network. Never paste a dataset into an issue or log.

## Use

On the **Network** page, paste a complete dataset in hexadecimal and check it. Nothing changes until the check passes and you confirm.

| Action | Rule |
| --- | --- |
| **Join** | Only when no active dataset exists. First boot creates a network, so replacing is the usual way to join one |
| **Replace** | Tied to the dataset you were shown; refused if it has changed since |
| **Restore** | Puts back the dataset that was replaced |

*Stored* and *attached* are reported separately. A dataset that is stored but never attaches is not rolled back automatically; use Restore.

If power is lost during a change, the prior dataset is restored at the next boot, before Thread starts.

**Not protected:** writes from the command line or a commissioner, joining by network key or PSKd on an empty device, and `DELETE /node`, which also erases the backup.

## Tests

[`test_dataset_import.py`](../tests/test_dataset_import.py) uses OpenThread's own parser and validator with simulated storage. It covers 29 rejected inputs, 36 injected faults and 974 simulated power cuts, including repeated ones during recovery. Commands are in [testing](TESTING.md).

It includes a negative control: commit `ea2c6359` could be left unable to boot by a reset between two key writes, and the test reproduces that.

Replacement, restoration and persistence also [passed on hardware](hardware-validation.md). Power loss during a change has been tested only in simulation, which cannot show real flash durability.
