# What's new in CLBOSS v0.17.4

2026-12-28.  Applies to CLBOSS v0.17.4 with the `xrebalance` plugin
v0.4.11 or later, on Core Lightning v26.04 or later.

CLBOSS v0.17.4 adds swap services and a fee limit for swaps, and
fixes faults found since v0.17.3.

## In short

- SATS Routing and Middle Way are built-in swap services on mainnet,
  next to `boltz.exchange`, and are used by default.  The option
  `clboss-swap-providers` replaces the built-in list with your own.
- A swap service may take at most 2% of the amount sent.  The option
  `clboss-swap-max-provider-fee-ppm` changes the limit; nothing
  limited it before.  A small swap can cost more than that while
  onchain fees are high, and is then not made.
- The option `clboss-swap-selection` chooses among the services that
  quote for a swap.  The default is the behavior until now: random,
  favoring lower fees.
- The command `clboss-set-price-level` sets the center of a peer's
  price level and starts a new round of trials around it.
- A swap whose preimage is already revealed counts as paid.  Before,
  such a swap could be started again and paid a second time.
- CLBOSS built with GCC 12.2, the compiler of Debian 12, crashed
  right after the cooperative claim of a swap.  That is fixed.
- RPC commands of the node hung while the node could not reach the
  Internet.  CLBOSS reads its input in a thread of its own.
- On Core Lightning v26.12 a channel candidate could be measured as
  having no capacity at all.  That is fixed.

## Upgrading from v0.17.3

Upgrade the `xrebalance` plugin to v0.4.11 or later; v0.4.11 has a
security fix.  On Core Lightning v26.12, a node that refuses
deprecated commands needs `xrebalance` v0.4.12 or later.  Then
install and restart.  With the default settings the two new swap
services are used and the fee limit of 2% applies.

## Details

The [release notes](https://github.com/ksedgwic/clboss/releases/tag/v0.17.4)
describe each change.  The [CHANGELOG](../../CHANGELOG.md) has the
full text.

## Credits

- [chrisguida](https://github.com/chrisguida) contributed the options
  that list the swap services and choose among them, SATS Routing and
  Middle Way as built-in swap services, the fee limit applied to the
  swap that is created, and the fix for the crash on a build with
  GCC 12.2.
- [vaibhavdabas16](https://github.com/vaibhavdabas16) contributed the
  per-channel figures in `contrib/clboss-channel-sizing`, the round
  identifier on the swap manager's requests, the fix for a closed
  channel announced as a new one, and the batches of the channel
  candidate preinvestigation that run on their own.
- [Mohil-Ahuja](https://github.com/Mohil-Ahuja) contributed the fix
  for a swap that could be paid twice, ran these changes on a signet
  node, and reported two faults fixed here.
- [sebsgent](https://github.com/sebsgent) contributed the fix for the
  hangs of RPC commands while the node cannot reach the Internet.
- [gavatron1010](https://github.com/gavatron1010) asked for swap
  services other than Boltz.
- [tsjk](https://github.com/tsjk) runs the signet swap backend that
  the swap changes were tested against.
