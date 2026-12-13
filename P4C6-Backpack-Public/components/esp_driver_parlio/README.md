# Local PARLIO RX EOF accounting fix

`parlio_rx.c` is derived from ESP-IDF 5.5.5, Apache-2.0. Upstream RX SHA256:
`500a7dbe012f7bf8d8de10c3be2b08d217247d8e9c091d2e02b18f9f03f8a5c7`.
The SDK installation is not edited. Common/TX source, headers and linker
fragments are taken from that SDK; its RX hash is checked during configure.

For finite external-EOF transactions:

- Stop the DMA channel at EOF before inspecting/remounting its descriptors,
  then reset its descriptor/FIFO state before starting the next transaction.
  Apply the same stop/reset before task-context and enable-time starts.
  PARLIO itself, its external clock and marker state are not reset.
- Recompute received length at EOF from actual descriptor lengths through
  `gdma_event_data_t.rx_eof_desc_addr`, independent of the RX_DONE interrupt
  cursor. GDMA may coalesce RX_DONE status bits.
- Invalidate the owned aligned head/body/tail allocations at EOF before
  merging or delivering the buffer. Cache synchronization of a partial
  descriptor rounds up to its cache-line size, not its received byte length.
- Keep the payload pointer in each queued transaction, so completion returns
  that transaction's payload rather than the most recently queued one.

No fields are truncated, padded or accepted by assumption: a genuinely
overlong/short field still produces its actual length and is rejected by
`video_input.c`. Infinite-transfer byte accounting and fake EOF behavior
are retained from the SDK.

The private descriptor stride matches the reviewed `gdma_link.c` allocator
(`ALIGN_UP(sizeof(dma_descriptor_t), PARLIO_DMA_DESC_ALIGNMENT)`). Re-review
this integration on SDK upgrades. The override is selected explicitly in
the project CMakeLists so existing build folders are reconfigured too.
