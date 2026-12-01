# CQ WW RTTY Cabrillo export

For a single-operator submission, enter the station's Cabrillo location and the
zone and location actually sent in the submission dialog, for example `DX` and
`15 DX`. Review any received exchanges flagged in the contest score. The
export does not modify the contacts in the log.

For multi-operator export, use the advanced Cabrillo header and select MULTI-OP
and ONE or TWO transmitters. Each QSO must carry the actual transmitter number
`0` or `1` in its ADIF extra field `APP_DECOLOG_CONTEST_TX_ID`. In a QSO's
detail window, use the Contest transmitter selector in the ADIF extra tab and
save the QSO. The same tab lets you review and edit the received zone and
location; clearing it also removes an existing numeric SRX fallback, as shown
in the dialog. The exporter stops at a QSO with a missing or invalid
identifier; it does not guess the transmitter. ONE means run or multiplier
signal; TWO means the appropriate transmitter according to the contest rules.
During an active CQ WW RTTY session both manual-entry forms also accept
the received zone/location and a transmitter selection for the new QSO. Leave
the transmitter unassigned when it is unknown; select it again for each QSO.

The operator must verify the QSO data, category, actual operating conditions,
and the generated file against the applicable rules before submission. The
application does not establish licensing, contest eligibility, or official
acceptance. This workflow has not been verified against the live upload robot.
