# cnode - to do

- **M's created keys made the way the C# NuGet package makes them.** For now `M_KEY_CREATE`
  fills the key from an ordinary generator (xorshift) started from the uptime count (the
  processor's cycle counter) at the moment of the ask and nothing else: plain random, not
  balanced. `opKeyCreate` in `src/m.c`.
- **Keys of other sizes.** `M_KEY_CREATE` takes the size wanted, but M's scheme uses 128 KiB
  keys only, so every other size is refused for now.
