# One window for every machine: pictures of the mock

For [specification 003](../../../../specs/003-one-window-all-machines/spec.md).
Taken from the Qt mock at 1280×800 points and twice the density, except where the
name says otherwise. Machines, people and repositories are sample data. The
conversation in the middle is a sample too: in the app its page is read-only
while its machine is away.

| Picture | Shows |
| --- | --- |
| `machines-light`, `machines-dark` | This computer and an SSH machine in one list, with a conversation of the SSH machine open |
| `this-mac-only-light` | Only this computer |
| `reconnecting-dark`, `offline-light`, `offline-dark`, `update-light` | A machine that is away, and what to press |
| `empty-light` | A machine without repositories (1100 points high) |
| `folded-light` | A folded machine with the number that waits in it |
| `long-names-dark` | A long machine name |
| `relay-dark` | A machine reached through the relay (1100 points high) |
| `other-window-light` | An SSH machine that is open in another window (1100 points high) |
| `zoom-125-light` | Interface zoom of 125% |
| `branch-narrow-light` | The branch button beside the Editor |
| `branch-compact-light` | The branch button in the compact window |
| `branch-locked-light` | A branch that cannot be chosen |
| `schedule-clock-light` | The schedule clock between the attachments and the permission |
| `schedule-clock-set-dark` | The clock with a schedule set |
| `schedule-clock-existing-light` | The menu of a conversation that has a schedule |
| `rejected-mixed-list-light` | The rejected list that mixes the repositories of all machines |

To take one again:

```sh
FaifoCodeMock --screen=workspace --state=machines --light --size=1280x800 --screenshot=machines-light.png
```
