# Shared CAT and the Yaesu FT-DX3000

## What changed

DecoDXLog owns the radio. A digital program connects to its shared CAT port with Hamlib NET rigctl. The default local address is `127.0.0.1:4533`. The timing correction is automatic and requires no change to the client's TX delay or split settings.

The [Yaesu backend in Hamlib 4.7.0](https://github.com/Hamlib/Hamlib/blob/4.7.0/rigs/yaesu/newcat.c#L2222-L2233) waits 300 ms after sending the FT-DX3000 release command outside CW. In v1.17.79 and v1.17.80, DecoDXLog retried after 220 ms and rejected the request after 260 ms. The client could report a rig failure even when the radio had already switched back to receive.

The first release command still goes out immediately. For model 1037 and external daemons with an unknown model, the retry starts after 650 ms and the client can wait up to 900 ms. Other identified models retain their previous release timings. A missing confirmation still blocks another key-up and dial restoration. During fake split, a briefly stale dial or PTT reading triggers a bounded recheck without repeating key-up.

During shared TX on a locally selected FT-DX3000, the periodic poll keeps frequency and mode current. The transmitting client can request fresh ALC, SWR and forward power individually. Each reading is cached for up to 1.5 seconds between requests. A pending meter read cannot hold up an incoming PTT release at the shared CAT server. The radio and driver can still take time to finish a command already in progress.

## Local comparison on 14 December 2026

On macOS arm64, both the JTDX `rigctl-jtdx` command-line client and Hamlib `rigctl` connected to DecoDXLog on isolated loopback ports. A real Hamlib 4.7.0 `rigctld` used model 1037 with a simulated USB-mode Yaesu CAT endpoint. The test moved the dial for TX, polled PTT, then released and restored the dial.

| Version | JTDX client | What the simulator recorded |
| --- | --- | --- |
| v1.17.78 | Two cycles completed | Immediate acknowledgement before RX verification |
| v1.17.79 | First release rejected with `RPRT -9` | Two release commands for one transition |
| v1.17.80 | First release rejected with `RPRT -9` | In a timed run the client saw the error at 264 ms and the successful backend reply arrived at 437 ms |
| Local fix | Two cycles completed | One release per cycle, RX confirmed before restoring the dial |

With the simulator rejecting optional meter probes during TX, the old background poll could also delay a PTT query until it returned `RPRT -11`. This was reproducible on v1.17.78 as well. With the fix, the JTDX client completed three longer cycles with 39 successful TX checks. The Decodium transceiver manager completed three simulated cycles, retained ALC polling and restored 7.074 MHz after transmitting at 7.0725 MHz. No dial change occurred while keyed.

## Repeating the regression checks

Run the following in a local test build. The Hamlib integration tests require `rigctld` on PATH. Check the QtTest log for skipped optional client binaries.

```sh
cmake --build build --target tst_rig tst_catshare tst_rig_hamlib tst_rigcontroller
DECODXLOG_TEST_SILENT=1 ctest --test-dir build -R '^(rig|catshare|rig_hamlib|rigcontroller)$' --output-on-failure
```

The tests cover fake split, delayed and missing replies, forced cancellation, the two meter scenarios and disconnection. The historical comparison, longer cycles and Decodium manager runs used separate local harnesses. The tests did not operate a physical radio or run the Windows applications.

If a station still drops out, record the UTC time, whether the drop occurred during TX or at release, the full client error details and the matching CAT lines in **Activity log**. The warnings distinguish early RX, unavailable PTT readback, client disconnection and a slow release.
