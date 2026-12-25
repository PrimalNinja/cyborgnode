# Cyborg Node - choices made, and what is not done

## Choices made

- **A transfer is finished when the call returns.** Nothing is asynchronous yet.
- **Reading does not remove.** Messages stay; each environment has its own place in each
  mailbox. Messages a reader cannot open are passed over for good, even if it gets the key
  later.
- **Stored data and messages are never removed.** There is no "remove data" ask. Only
  removing a key frees heap. Freed pieces are reused but neighbouring free pieces are not
  joined, and pages are not given back to the pool.
- **Duplicate and create start a fresh copy of the program**, not a copy of the original's
  memory. That is the harness's "duplicate me" and "create a new one of my type". A vCPC's
  duplicate is the full copy described under vCPC mode, and is a separate call.
- **A vCPC is 16 MiB.** The Z80's memory is 4 MiB of it; the rest is the vCPC program's own
  variables, its heap (its own files live there) and its stack.
- **A new client and a like version start with no keys.** The harness's "create a new one"
  gives new keys.
- **NODE is on Z: in every vCPC**, so a client can run it and be refused.
- **NODE talks through Z80 port #CE.** CyborgOS's kernel is not involved and was not changed.
- **A control vCPC started again after a fault** gets the usual command line, not the one
  the node was booted with.
- **`vcpc+net` is gone**: the network is given with NODE NET or F11.
- **A vCPC's turn ends at every timer tick** (100 a second), whether or not another vCPC
  is waiting.
- **Esc twice, F11, F12, Control + ] and Control + \ are the hypervisor's own keys** and
  never reach a vCPC.
- **The network is given by the control vCPC or from the console.** A client cannot give it
  to another.
- **Up to 16 connections at a time**, 4096 bytes waiting each way on each.
- **A vCPC that is not in front keeps running** but is not drawn and gets no keys.
- **The vCPC source in `src/vcpc/` is a copy** of cyborg-os-vcpc's `src/`, taken with the
  hardfile and AmigaOS work in it, with the Cyborg Node part added. Every line changed or
  added for cnode is marked.
- **The tamperproof check is Rolling Hash 2, 64-bit**, computed over each chunk.
- **Chunks are 1024 bytes of data.** This is inside M and invisible to environments.

## Not done

- **N's card and stack.** N answers by itself; there is no network card driver, no TCP/IP,
  and nothing of the hypervisor's part of a card (its buffer tables and their registers).
  CyborgOS's NET is off, and the vCPC's node-to-node commands (RMOVE, RCOPY, SLOTD) have
  nothing to talk through.
- **"Duplicate me" and "a like version of me" as CyborgOS commands.** A client asks for them
  with Control + T then D or N for now. CyborgOS's own key manager does not talk to M yet.
- **A list on Esc twice.** Esc twice brings the console to the control vCPC; the list is the
  NODE command, typed there.
- **Keys for a client from the control vCPC.** A client starts with none and can only add
  its own.
- **Mail waiting for an environment that has ended** is not cleared in M.
- **A vCPC's own files are lost at power-off.** There is no disk driver, and nothing is
  written through M yet.
- **The key asks in `docs/plan.md` section 4** (give up for one holder against revoke for
  all, an owner mark, a grant ask).
- **Keys the hypervisor hands over are generated at boot**, from the timestamp counter.
  There is no way yet to hand real key files in from outside.
- **1 holds a starting key for the moment it hands it to M.** It is the trusted part.
- **No pi ride.** Both layers use the keys as they are.
- **At most 64 environments at once** (a table size, not a design limit).
- **The keyboard is a US layout**, looked at 100 times a second and whenever a vCPC asks for
  keys; no keyboard interrupt.
- **No graphics.** The console is text.
- One CPU. BIOS/Multiboot boot only. The hypervisor maps the first 128 MiB of RAM.
