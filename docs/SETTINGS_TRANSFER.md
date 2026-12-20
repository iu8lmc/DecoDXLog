# Settings transfer: current implementation

This document records the current, incomplete transfer scope. A settings export
is not a log backup and does not contain QSOs or credentials. Existing log
backups remain necessary when moving a station to another computer.

Service credentials have a separate opt-in protected JSON export and import.
The operator supplies a file password; the file contains only authenticated
encrypted credentials. It is not stored in the application's settings. General
service accounts and QRZ Logbook/eQSL accounts bound to a station profile are
included. Profile credentials are matched by station UUID, so import the
settings and station profiles first. Cloud session tokens are device-specific
and are excluded. The settings window tells the operator to sign in again on
the destination; an isolated macOS application check verified the notice and
the partial-export controls. Existing or replacement-pending credentials are preserved.
Passwords stored for individual cluster nodes are included in the protected
file. Import requires a matching source ID, host, port, login and source type;
existing passwords are preserved. Imported passwords are bound to that endpoint
and must be entered again if it changes. Legacy node passwords without an
endpoint binding retain their existing behaviour until replaced.
The system keychain is also checked for an existing entry when the local
metadata is absent. An unavailable or timed-out keychain check stops the
import instead of assuming the entry is absent.
A synthetic A/B integration test exports every registered non-Cloud service,
including both profile-specific service types, and imports into a database with
different profile row IDs. It verifies the restored values, preservation of a
local account, Cloud exclusion and a repeated import. The keychain is simulated
for this test; the separate native macOS check is described below.
A silent A/B test verifies that a read failure preserves an existing target
file, a successful retry replaces it with the protected data, and the open log
cannot be used as the export destination.
Export stops if a service credential is awaiting replacement, or a stored
profile credential no longer has a matching active station profile. This avoids
producing a protected backup that silently omits those credentials.
Stored credentials for an unrecognized service also stop a complete export;
an explicitly requested partial export counts them as omitted. The inventory
check detects such an entry even when it appears during an export.
The legacy `qsl/clubLogApiKey` is excluded from the plain file and included in
the protected credential file. On import an existing destination key is kept;
otherwise the key is saved in the system keychain and made available to the QSL
controller. A key that was already present in the ordinary settings remains
there; importing does not automatically migrate existing keys. Personal tokens
beginning `cl_` are rejected from this legacy path. Older transfer readers
reject the additional entry. Synthetic A/B tests cover protected export,
keychain failure and retry, existing-key preservation, re-export, cancellation
while the keychain is pending and controller reload. The keychain is simulated
in these tests. A separate macOS A/B test exported the synthetic legacy key,
imported it into a uniquely named native keychain service, loaded it with a
fresh controller and removed the test entry. QtKeychain selected the legacy
file-based macOS keychain. No Club Log server was contacted. A source key change during
export leaves the previous file intact. If both a legacy settings key and a
keychain key exist, complete export requires review rather than silently
choosing one. If another key becomes active during the keychain write, the
import reports the conflict and leaves that local key active; the newly stored
key remains in the keychain for review.
The Club Log `cty.xml` download now recognizes a restored key before the QSL
controller has finished loading it and waits for the keychain when a legacy
key is needed. A personal REST token bypasses that legacy lookup. The A/B
request-selection and delayed-reader tests use synthetic credentials, including
read failure and an already selected key. The complete asynchronous download
path has not been exercised against a real keychain or Club Log server.
Editing a restored secure legacy key now writes through the keychain rather
than copying it into the ordinary settings. Removal waits for the keychain
result; a failed replacement or removal retains a pending-review marker.
A synthetic A/B controller test covers successful and failed editing, failed
removal and a successful retry. Existing legacy keys already in ordinary
settings still use their original storage path.
During export, the credential inventory, station identities and cluster
sources are checked again before the file is committed. A change detected
while the keychain is being read cancels the export and leaves no new file.
The operator may explicitly select a partial export to save the available
credentials without modifying unavailable ones; the result states how many
were omitted. This option is off by default. The omission count is protected
inside the file and is also reported when that file is imported.
Partial files require a version of DecoDXLog that understands this omission
count; earlier builds reject them. Complete protected files retain the previous
format.
An isolated macOS application check confirmed that partial export starts off,
turning it on reveals the incomplete-file warning, and the password inputs
remain masked. The check used a synthetic log and settings directory with audio
disabled.
Custom cluster login commands are omitted from the plain settings file because
they may contain passwords; they are included in the separate protected file.
Unknown fields in cluster sources are excluded and counted in the preview,
with credential-like field names counted as sensitive omissions.
An imported cluster source with an unknown non-sensitive option is rejected
instead of silently dropping that option. Legacy command and credential-like
fields are still removed before staging; an A/B test verifies both behaviours.
New cluster sources are imported disabled, so they cannot connect before their
credentials and commands are restored and the operator reviews them. Existing
destination sources retain their original enabled state and configuration.
The cluster assistant's ranking and station-feasibility preferences are
portable. Their JSON is checked for supported fields and types: invalid or
unknown data is counted and omitted on export, and rejected on import. An A/B
test compares simulated recommendations before and after transfer.
The current spot filter, named filters and alert rules are likewise validated
before transfer. Unsupported or malformed content is omitted and counted on
export, and rejected on import without replacing the destination setting. An
A/B test uses the real spot-filter matcher and checks all three stored groups.
Another silent A/B test saves a filter, named filter, alert rule and assistant
preferences through the real cluster controller, imports them into a clean
settings store and constructs a new controller. It verifies the restored
values and applies the saved filter to synthetic 60m and 20m spots.
A silent macOS A/B test imports an enabled source into an isolated log, starts
the real cluster controller and observes no connection to a local test server;
enabling that source then connects to the same server.
Import settings and restart first, then disable the matching cluster source
before importing protected commands. Source ID, host, port, login and type must
match; existing commands are preserved. The restored commands remain stored in
the application's ordinary cluster settings as they were on the source system,
so the destination's settings file must be protected accordingly.
Automatic QSL uploads are disabled before any credentials are imported and can
be re-enabled afterwards. If a keychain write fails, the operation reports how
many entries were saved; retry keeps those already stored. When a HamHub
credential is actually imported, its link is disabled before the credential
is written and can be re-enabled by the operator. Synthetic keychain tests
cover wrong passwords, changed ciphertext, profile mapping, conflicts
and source changes. The settings-window controls were also checked in an
isolated macOS app with synthetic inputs; an actual system-keychain round trip
was subsequently verified with synthetic credentials using the macOS legacy
file-based system keychain. The data-protection keychain path remains untested.

A separate macOS test used the real cluster controller and an isolated
synthetic log to export, clear and restore login commands from a protected file.
It checked that an existing destination command is kept and that the source
remains disabled. The native credential-store save/read/remove test also passed
with isolated synthetic services. QtKeychain reported the legacy file-based
macOS system keychain, rather than the data-protection keychain.

The JSON contains classified QSettings values, station profiles identified by
UUID, and selected resources. Device values require explicit selection at
import; CAT, rotor and automatic QSL uploads are disabled when these values are
applied. Existing conflicting resources and station profiles are preserved.
Unsigned 64-bit settings larger than the signed 64-bit maximum use the existing
version-pinned Qt value envelope: ordinary JSON numeric conversion otherwise
changes them. A synthetic A/B round trip covers zero, both sides of that
boundary and the maximum value, including reopening the destination INI file.
Non-finite floating-point values in scalar or standard map/list settings are
omitted and counted rather than silently becoming JSON null. Such values in
packed incoming settings are rejected, and direct import leaves the existing
destination value intact. Synthetic A/B tests cover NaN, infinities, a nested
value and an ordinary finite value.
Personal DXCC exceptions in `cty-eccezioni.txt` are now included as a portable
resource. On a destination with an existing file, new exact calls and prefixes
are appended while a conflicting local entry is retained and reported in the
activity log. Repeated imports do not duplicate entries; the source's last
entry for a repeated key is used, matching the country lookup parser. Existing
local comments remain intact. Invalid non-comment source lines are reported as
an error rather than silently discarded. Older application versions that do not
recognize this resource reject files containing it. A synthetic A/B test
reproduced its omission before the fix, verifies new/conflicting entries and
the actual country lookup, and checks malformed input and a repeat import. A
separate isolated macOS application test staged the transfer, restarted and
verified both the applied lookup and the reported local conflict.
An isolated macOS application A/B test also transfers a synthetic CTY.DAT and
checks a real DXCC/zone suggestion after restart. With a differing local
CTY.DAT the local zones are retained; without one the imported zones are used.
The source file is removed before startup to verify the transfer is self-contained.
Before writing a new CTY.CSV or CTY.DAT, import now checks the pair the
destination would actually load, taking its existing files and bundled CSV
version into account. It also compares the DXCC assigned to each DAT primary
prefix with the source mapping, or with the existing mapping when importing a
CSV beside an existing DAT. A synthetic A/B test covers references that both
parse successfully but assign different DXCCs. If the pair is incompatible, it preserves the files and
leaves the import pending with guidance; after the destination reference is
corrected, retry completes. The automatic DAT download is deferred while this
specific conflict is pending so it cannot change the files under review;
manual update remains available. If the operator cancels that pending import,
an automatic download that was actually deferred resumes in the same session.
A synthetic A/B test covers both conflict
directions and retry. An isolated macOS application test checks the Italian
notice, retry, cancellation, and automatic download behavior using a loopback listener.
Exports containing CTY.DAT include the effective CTY.CSV reference used on
the source, including the built-in reference when it overrides an older local
file. The reference is used only for comparison and is not installed as a
destination file. An A/B test checks an older local CSV and a simulated
different bundled reference. Older transfer files without this reference stay
readable, but cannot prove the source's built-in mapping across versions;
older application versions reject the new resource.
A separate opt-in macOS test copied the user's existing CTY.DAT to a temporary
source, transferred it, and compared the restored bytes and lookup results for
more than 300 entity prefixes and five sample calls. The original file remained
unchanged. The comparison used the repository's bundled CTY.CSV; it does not
test an independently updated CSV or a native Windows or Linux installation.
Another isolated macOS A/B test imports a synthetic Club Log cty.xml into the
application-local resource directory and confirms that the actual controller
loads its entities after restart. A different existing local file is preserved
and loaded instead. The test data root is isolated from the user's Club Log
cache; the test does not exercise a live download or native Windows paths.
The Club Log resource is checked for complete XML and at least one parseable
entity before export and import. Gzip files remain supported, with a 32 MiB
decompressed limit for transfer validation. A synthetic A/B test rejects a
truncated file without changing the export or destination, and round-trips
valid XML and gzip. A separate local test copied the user's existing Club Log
cache to a temporary directory, transferred it and loaded over 300 entities;
it did not contact Club Log or modify the original file.
An isolated macOS application A/B test also imports a synthetic MASTER.SCP,
starts the real Super Check controller and verifies that the imported call is
searchable. When a different local MASTER.SCP already exists, the local file
and its calls remain in use. The test uses an explicitly isolated data root;
native Windows and Linux paths have not been tested.
Local declarative award rule packages and their archived versions are included
from the application-local `awards` directory. They are validated as data,
and unknown fields or credential-bearing source URLs are rejected before
export. Import checks the local catalogue first; a different rule with the same
version or an overlapping validity interval is kept local and reported. The
source file names are not used as destination paths, and repeated imports do
not create additional catalogue entries. A synthetic A/B test verifies active
and historical packages, a local conflict, repeated import, and rejection of
an unsupported field. A separate isolated macOS application test stages a
rule, restarts and verifies the award appears, both without a conflict and with
a conflicting local rule. The isolated application test also imports two
non-overlapping versions and verifies contacts from both periods after restart,
with and without a conflicting local version. Separate calculator and import
tests check that each QSO uses the version valid on its date regardless of
package order; the latest version supplies the title and target for the
combined statistics. Older versions that do not recognize these
resources reject transfers containing them.
Case variants of the local TQSL path, CW neural-model path and Cloud identity
or sync cursor are rejected instead of being treated as portable keys. A/B tests
cover crafted files and direct imports; they run on macOS and do not substitute
for a native Windows Registry test.
An automated source inventory also checks one-character case changes at every
letter of each key in the Cloud policy's local-only list against the settings
transfer, including export and direct import; a forged TQSL alias is also
rejected before staging. It catches regressions for that list; it is not an
exhaustive test of all combinations or dynamically generated keys.
For contest audio, an A/B controller test transfers synthetic binary device IDs.
Without device import the destination's default choices remain; with device
import, unavailable IDs remain unselected rather than silently falling back to
the default device. No recording or playback is started by the test or import.
A silent offscreen macOS test exercises the settings-window export, preview and
import preparation in separate application processes, then restarts against a
second isolated log. A log-color preference transfers, while an unselected CAT
port remains local. The paired test includes device settings and verifies that
the incoming CAT profile is present while the destination's active radio and
port remain selected. Both variants also seed synthetic sensitive settings,
check that their values are absent from the exported JSON and verify that a
local sensitive setting survives import. These tests do not cover a physical
radio, protected-credential files or other native platforms.
The settings export refuses the active configuration file, the open log and
SQLite sidecars, including paths resolving to the same underlying file.
A settings export validates device data, resources and transfer metadata before
replacing a file. It requires atomic file replacement; on a write failure the
previous export remains available.
A silent isolated macOS application A/B check verified rejection of the active
configuration path and a symbolic link to it, and successful export to a
separate JSON file. The configuration remained an INI file in each case.
QSL card templates are included only when the image can actually be decoded;
the destination also checks the image data before importing it.
An isolated macOS application A/B test imports a synthetic card, deletes its
original image and verifies the actual card controller loads the restored
image dimensions and text after restart. With a conflicting destination file,
the existing local card remains loaded and the import stays pending. The
separate painter test compares the rendered image pixels; the application
probe does not inspect a printed card or test Windows and Linux paths.
An image reference without its matching resource is rejected during validation
instead of producing a file that fails only when import is prepared.
Card layouts are checked against the supported field schema; unknown or
incorrectly typed properties stop the transfer rather than being silently
discarded or copied into the plain settings file.
Window positions and sizes are device settings, while panel visibility and
layout preferences remain portable. Older transfer files that placed window
geometry among portable settings retain it only when device import is selected.
The rotor window's light or night theme is portable; its screen coordinates
and dimensions remain device-specific.
Existing local window-mirror settings are retained as a group. New imported
mirrors have mouse forwarding disabled until the operator reviews the target
and explicitly enables it. Reserved setting names with altered letter case are
rejected on import to prevent collisions in case-insensitive settings stores;
existing mirror group names are compared without regard to case. This behavior
has been tested on macOS, not with a native Windows registry. The settings
preview explains the forwarding behaviour.
A macOS offscreen A/B test creates and reloads the actual WindowMirror object
on both sides of the transfer, then verifies that a local re-enabled choice is
retained on a repeated import. Forwarding to a real Windows window remains
unverified by that test.
An A/B test also transfers the contest audio-folder QUrl containing a Windows
drive, spaces and Unicode. Portable-only import keeps the destination path;
explicit device import restores the URL value. This checks serialization on
macOS, not the availability of that Windows path or a Windows execution.
The preference for choosing LoggedADIF or structured QSO messages is portable;
UDP ports and forwarding addresses remain device settings. An A/B test feeds
synthetic protocol messages through the real receiver before and after transfer
for both preference values, without opening a network listener.
The N1MM port has a separate review: import keeps the destination port and
stores the proposed source port locally without starting it. In Connection
settings the operator can load that port into the field and explicitly press
Apply, or discard the proposal. Invalid ports are rejected and an existing
pending proposal is preserved. An isolated macOS A/B app run verified that
device-off leaves no proposal, device-on retains the proposal with the listener
off, and explicit Apply starts the synthetic UDP listener and clears it.
The local API port follows the same review process. Its API token is never
included in the ordinary settings file and an existing local token is kept.
A separate isolated macOS A/B run checked that the imported port remains off
until Apply; the test then started the local interface on a synthetic port.
Imported UDP listener, multicast and forwarding values also wait for review;
the destination values continue to be used until Apply. The operator can load
or discard the proposed values. A silent macOS app A/B test checked a loopback
forwarding address and a synthetic port before and after Apply; the multicast
review was checked by a separate settings test, not with a live multicast feed.
An isolated macOS A/B check verified that discarding UDP, N1MM and API
proposals reports a write failure and retains them when settings are read-only;
discard succeeded after write access was restored. Applying these network
fields now saves them before changing the running listeners. A separate
synthetic application A/B check verified that a failed write retains the old
runtime ports and proposals, while a retry after restoring write access applies
the proposed ports. It did not use real external clients. The repeatable
`tests/tools/settings_network_review_probe.py` checks full application and
partial review across application restarts with a fresh synthetic log; an
unselected API port remains pending. On POSIX it also checks a read-only
settings directory and a retry after permissions are restored; that part is
skipped where POSIX permissions are unavailable. It was run on macOS.
DecoLink and HamHub enabled states and ports likewise wait for explicit review;
existing local link settings are retained. The review buttons apply each link
immediately, or discard the proposal. A silent isolated macOS A/B run checked
that disabled local links remain disabled after import; after explicit action,
DecoLink listened on a synthetic loopback port and HamHub remained unable to
connect without a password. No real Decodium or HamHub client was used.
Additional macOS A/B checks with a read-only settings store verified that apply
and discard retain the proposal when saving fails; both succeeded after write
access was restored. The checks used isolated synthetic settings.
The preference to show the log chooser at startup is portable; the default log
path and the local log list remain on the destination. A test exercises the
real log-library controller before and after transfer.
Log-library entries are excluded from the file and cannot be restored even
when device settings are selected, because their paths refer to another machine.
An isolated macOS application A/B check staged this preference and restarted:
the log chooser appeared and the destination default-path value remained
unchanged. The fixture used a temporary log, an offscreen display and muted
test mode; it does not establish Windows or Linux behaviour.
Earlier version-1 files can contain that preference, backup schedule and
retention, the log chooser preference, or the rotor window theme in the device section. The reader migrates
these specific preferences into the portable section, validates them, and gives
precedence to a portable value if both are present. Device ports are not moved.
For the migrated boolean preferences, old files may use booleans, text
values or numeric 0/1; other numbers are rejected. This compatibility check is
covered with synthetic files and has not been verified against a Windows registry.
An isolated A/B test creates two independent settings stores and exercises the
real world-clock controller before and after transfer. It compares the selected
city, footer cities and displayed city IDs without using network services.
The backup schedule and number of retained copies are portable preferences.
The destination's backup directory and enabled state remain local during a
portable-only import. Changing retention affects future backup cleanup.
The import review warns about that cleanup when the file contains a retention
setting. An isolated macOS application A/B check verified the warning is
hidden without that setting and visible when it is present.
Voice-keyer recordings and their labels are reconciled slot by slot: a local
recording kept because it differs from the imported one keeps its local label.
The same applies when the source has no recording for a locally recorded slot.
When a matching station profile differs from the imported one, its identity is
included in the existing-items-kept activity report after import.
CRX logbook and Wavelog station selections are account-specific. If the
destination already has that service's credential, a replacement pending, or
an existing selection, its local routing is retained and differences are
reported. On a fresh destination the source selection can be imported.
An existing cloud session also keeps its local server and sync preferences, so
the import cannot silently redirect its existing credential to another server.
For a Wavelog selection with a recorded server binding, the imported selection
waits while credentials are missing. It is retained for the matching server
and cleared if the operator configures a different server.
A missing binding is reconstructed at export when the source server address
is available; otherwise the unbound selection is omitted and counted. Older
transfer files with an unbound selection leave it for manual selection and
report it as kept rather than assigning it to an unrelated server.
A silent synthetic test exercises that wait across separate controller starts
and a separate process, for both matching and different server addresses.
A separate local A/B test imports the settings and an actual protected
credential file together using a simulated keychain and the real QSL controller;
no online service is contacted.
After the transaction and interrupted-selection changes, both Wavelog A/B
tests were rerun on macOS: matching and different server addresses still
retain or clear the imported station as intended. This is a simulated-keychain
test, not a native Windows/Linux credential-store or network test.
Import is retriable rather than globally atomic: if a later step fails, new
profiles or resources written by earlier steps can remain, while the pending
import is retained. A regression test repairs a missing profile and retries;
existing destination resources stay unchanged and profiles are not duplicated.
A separate offscreen macOS A/B test launches the application with an isolated
log and pending import. A matching operating location imports the profile and
logs success; a different grid keeps the import pending, preserves the local
profile and records the explanatory error. It checks the activity output and
database. An additional offscreen A/B probe opens Setup in the real application
and verifies that the pending error and cancellation control are visible;
cancelling removes the pending import while preserving the original profile.
The probe checks QML visibility and text, not visual layout or accessibility.
After the unknown-section and structured-device validation changes, the
application and journey test were rebuilt together and the isolated offscreen
export/import, conflict/cancellation and interrupted-startup A/B scenarios
were rerun successfully on macOS arm64. These are synthetic fixtures, not a
native Windows or Linux interoperability test.
Within the station-profile import itself, all new profiles and their normalized
operator and location records now share one database savepoint. A simulated
failure on the second profile rolls back the first; after correction, retry
imports both without duplicates. Profiles, contest goals, campaigns, QSL
planner data, award claims and activity reports now also share an outer log
savepoint. An A/B test rejects a QSL cost after importing profiles and goals,
verifies their rollback and then retries successfully. Files and native
settings remain separate stores, so the complete import is still not globally
atomic.
Resource writes now occur after the log-backed stages succeed. A synthetic A/B
test forces a database failure and verifies that the new voice recording is not
written and the old label remains; on retry, the recording and new label are
restored. A later resource or settings failure, or a crash between stores, can
still leave resources without their matching settings. For reported in-process
failures, newly created voice files are removed when their identity and content
still match the imported file; existing files are retained. A direct A/B test
checks deletion of an unchanged created file and preservation of a replacement
with the same bytes but a different identity. The POSIX settings-write failure
test now fails before resource writes because the review marker is synced first;
it therefore does not exercise post-write cleanup. A separate integrated A/B
test creates a conflicting destination QSL template: resource import reaches
the voice write, the later card check fails, the new voice file is removed and
the existing card and local label remain. After resolving the conflict, retry
imports the voice file and matching label. This cleanup is
best effort, not atomic against concurrent filesystem changes or a crash. The pending import can
be retried; review voice recordings and labels before transmitting them after
an interrupted import.
Before writing imported voice files, a device-local review marker is synced.
It remains after failure or cancellation and blocks voice playback until the
pending import is finished or cancelled and the operator explicitly confirms
the recordings and labels in the voice-keyer panel. A successful retry removes
the marker only if the failed import was not cancelled; after cancellation a
later import cannot clear the earlier manual-review requirement. Synthetic A/B tests cover failure, cancellation, retry and the real
voice controller with audio muted. The application and QML compile on macOS;
when clearing the marker fails, it is restored in the in-process settings cache;
a POSIX permission A/B test verifies the failure and successful retry.
an offscreen application A/B test also verifies the Italian notice and review
button visibility with and without the marker. A separate offscreen capture of
the Italian voice panel was visually inspected at 760 × 520: the warning and
review button were readable. A 360 × 250 capture exposed clipping; the panel
now scrolls and wraps its controls. An A/B offscreen test verifies the warning
visibility and scrollable content at that size, and a new capture shows the
complete warning and confirmation button. A normal-state capture at 760 × 520
also showed all eight slots and audio controls without the warning. The same test moves the content to
its lower extent programmatically in both cases. Mouse-wheel interaction and other
platforms remain unverified. A separate macOS test forces a resource-import
failure in a child process, kills it after the failure and opens a fresh voice
controller: the review guard persists until cancellation and explicit review.
This does not simulate a kill during a file or settings write or a power failure.
The test checks Qt's crash exit status only on Unix, where that assertion is
portable; on other systems it checks that the child stopped and verifies the
persisted state. The non-Unix path has not yet been executed.
Settings are explicitly synchronized before the pending record is removed; a
POSIX permission-failure A/B test verifies that the record survives and the
same import succeeds after write access is restored. The log transaction is
now committed only after settings synchronization succeeds; on a synchronous
settings failure it rolls back imported log data and restores the previous
station and award profile selections in memory. An A/B test checks a denied
write and retry with an existing local station. A crash or error between the
two stores' commits still prevents a global atomicity guarantee. Before
changing those selections, a recovery record is synced with the pending import;
the next startup restores them before retrying or reporting a different log,
and cancellation restores them too. Saved log filters are included because
they may reference a station profile ID; older recovery records without that
field leave existing filters unchanged. A synthetic restart test persists an
interrupted record and exercises recovery, retry and cancellation; it does not
simulate a power failure or a filesystem that violates its sync guarantees.
A separate offscreen macOS A/B test starts the actual application in a new
process with isolated settings and logs. With the matching log it recovers the
selections and filters and completes the pending import; with a different log it
recovers them and keeps the import pending. The interrupted state was seeded
by the test rather than produced by killing the application mid-write.
If staging or cancellation cannot be written, the previous pending state is
restored in memory; a separate POSIX permission test covers both failures and
successful retries. This is not a claim of a globally atomic cross-file import.
References from the active station, QSL selections and campaigns are now
checked before files or profiles are written. A matching deleted station is
not reactivated implicitly; the import stays pending for review.
Station-profile tests compare every operator-facing field across export,
parsing and database import, including location, dates, equipment and power;
the existing destination default remains selected. Invalid field types in an
imported profile are rejected instead of silently turning into empty values.
Unknown station-profile fields are rejected before staging, rather than being
silently discarded. A synthetic A/B test checks rejection with no pending
import, preservation of an existing pending import, and successful staging of
a supported profile. An unknown top-level section is also rejected before
staging rather than silently removed; an A/B test verifies that destination
settings remain intact and that the supported file imports successfully.
The newer unsupported-section and structured-profile validation messages have
Italian translations. A Qt translation A/B test loads the compiled Italian
catalogue and verifies the top-level section error; it does not inspect the UI.
An isolated offscreen application A/B test also verifies that the Italian error
text is assigned to a visible QML notice for a file with an unsupported
section, and that a supported file can still be prepared. It checks the notice's
visibility property and text, not its rendered geometry or accessibility.
A two-database A/B test also verifies that operator and operating-location row
IDs are reconstructed from their names rather than copied: conflicting source
and destination row numbers resolve to the correct operator and location.
Before writing resources or profiles, import checks for operating locations with
the same key but a different grid or DXCC. Such conflicts stop the import and
leave it pending for correction, preventing a local shared location from being
silently changed. Conflicts between two incoming profiles are also rejected.
The profile write repeats the location comparison within its database
transaction and preserves existing shared operator and location labels.
On the next start the error is shown in Settings as well as in the activity
log, with guidance to correct the profiles and retry or cancel the import.
An isolated silent macOS application run with a staged synthetic conflict
confirmed that the Italian explanation and cancel control are visible after
restart; the separate database A/B test verifies correction and retry.
Custom New QSO field definitions, including formulas and legacy IOTA entries,
are carried as settings. Malformed definitions are omitted from an export and
rejected on import so they do not overwrite a working destination definition.
Definitions containing unknown properties or nested values where simple fields
are expected are also omitted and counted on export, and rejected on import;
this prevents unrelated data from being copied into the ordinary settings file.
Local recovery snapshots of malformed custom-field settings are not transferred:
they can contain arbitrary original text. They remain on the source computer,
are counted as omissions and cannot overwrite recovery snapshots at destination.
An A/B test evaluates the same derived-field formula before and after a staged
import, then stores its result in a synthetic QSO in the destination log.
Unclassified and credential-related QSettings values are counted but excluded.
For generic structured QSettings values, nested map and JSON object keys that
look like credential fields also cause the entire setting to be omitted and
counted; import rejects such values. This name-based check cannot identify
every secret placed in arbitrary free text, so credentials belong in the
separate protected transfer.
Typed URLs and URL-like endpoint fields are also checked for embedded user
information and credential-named query parameters before ordinary transfer.
The settings window displays those exclusion counts immediately after export,
and reports separately if the saved file cannot be reopened for its summary.
A silent, isolated macOS application A/B run checked the actual QML save handler:
one synthetic installation displayed 0/0 exclusions and another displayed 1/1;
both counts matched their exported JSON files. The settings-window capture also
showed the result message after the export.
The cloud server address is excluded from a plain export if its URL contains
user information, a query or a fragment; the same forms are rejected on
import. This prevents passwords or tokens embedded in a URL from being copied
into the unprotected settings file. A normal server URL is transferred.
Radio profiles accept only the expected scalar field types; nested values and
connection addresses containing user information, query strings or fragments
are excluded from export and rejected on import. Invalid radio profiles are
counted as omitted rather than copied as an opaque object.
Unknown radio-profile fields are excluded and counted in the preview; fields
with credential-like names are counted separately as sensitive omissions.
When reading a transfer file, unknown or credential-like radio-profile fields
instead cause rejection rather than being silently dropped. A synthetic A/B
test checks both rejection and successful reading of a supported profile.
On device import, radio profiles merge by ID. Existing local profiles and a
valid local active selection are preserved; conflicts are reported. A malformed
local profile list is kept for repair instead of being overwritten.
If the active selection is missing or invalid, import preserves the first
valid local profile, matching the radio model's fallback, and preserves its
local CAT defaults. A/B tests instantiate the actual controller for both
cases with synthetic profiles; no physical radio is used.
The radio controller now also retains unrecognized fields on an existing local
profile when a known CAT setting is edited. A synthetic controller A/B test
imports a second profile, edits the local one and verifies the extra field and
the imported profile remain available after reopening the controller; no CAT
connection is opened in that transfer test. Separate model-selection tests
also pass; one emitted a rigctld process-shutdown warning.
When incoming radio profiles are present but the destination has only legacy
CAT fields and no profiles, import first preserves those fields as a local
profile and keeps it selected. A/B tests cover absent and empty profile lists,
repeat import, re-export, and manual selection of the imported profile using
the real controller. Legacy source files containing CAT settings without a
profile are converted to a stable imported profile; existing local radios stay
selected, and repeated imports do not create duplicates. A/B tests cover both
legacy and profiled destinations and an empty destination on macOS, with a
simulated controller and no physical radio. If the legacy CAT fields cannot
form a valid profile, they are kept out of the destination and reported for
review; correcting the values permits a subsequent import.
Identifiers are trimmed consistently with the radio-profile model, and files
with IDs that collide after trimming are rejected.
Invalid rotor-gateway configurations are rejected in the file preview and
before staging rather than silently discarded during import.
Unknown or sensitive extra fields in imported rotor-gateway configurations
and watched-file entries are also rejected; source-side export continues to
count and omit such fields. Synthetic A/B tests cover both paths on macOS.
Watched-file enabled flags accept booleans and legacy true/false or 0/1 values;
invalid structured values reject import and are counted as an omission on
export. Imported watches remain disabled regardless of the incoming flag.
Legacy radio settings used as defaults by incomplete local profiles are also
kept when a local active profile is retained, including the reserved serial
ports and the Decodium port exclusion.

Band-to-radio and band-to-rotor routes belong to the device selection. After an
operator imports device settings, automatic rotor following, automatic band
routing and the shared CAT listener (including LAN access) stay disabled until
the operator enables them on the destination. A portable-only import does not
change the destination's existing hardware routes or these switches.
An imported serial CW keyer port is retained for review but is not opened at
startup; the operator can enable it from the radio settings after checking the
port. Existing installations retain their previous automatic keyer behaviour.
An imported neural CW model path is likewise retained but not loaded until the
operator chooses the model on the destination. Existing installations retain
their normal model-loading behaviour.
Watched ADIF files merge with existing paths and imported entries start disabled;
Decodium log recovery is disabled for review. Source-log recovery timestamps
are omitted because applying them to a different log can skip contacts.
A macOS A/B test uses synthetic Windows and Linux paths: portable-only import
keeps the local paths, whereas explicit device import retains the incoming
strings with the new watches and Decodium recovery disabled. This checks stored
state only; it is not native Windows or Linux filesystem verification.
An isolated macOS A/B check used the real application and a synthetic log:
a shared CAT listener enabled in the baseline accepted a localhost connection;
after staging and importing device settings that requested the same listener,
the restarted destination refused that connection. No radio was attached.

The selected station in Awards and station-specific saved logbook filters use
station UUIDs in the transfer rather than database row numbers. During import,
the UUID is resolved against destination profiles. An older transfer containing
only a numeric Awards profile leaves the destination selection unchanged;
saved filters with an unmappable old row number are not imported, and a local
filter with that name is preserved. Saved filters merge by name; a conflicting
local definition is kept and listed among the retained items. The explicit
all-stations selection is preserved. A/B tests cover different row IDs,
conflicting filters and legacy files; a separate isolated macOS application
run generated a saved filter through the actual QML settings component. The
application exported it, staged it on a second synthetic log whose row 1 was
a different station, and restarted. The restored profile mapped to row 2 by
UUID; the restarted logbook applied that profile and the original text filter.
That full offscreen application sequence is now an automated macOS regression
test, run again after the interrupted-import recovery changes; it uses separate
synthetic logs with different local profile IDs.
The automated settings suite now creates its own QtCore Settings QML fixture
when no external fixture is supplied, then stages and imports the filter into a
second temporary database with a different station row ID. This makes the
round-trip check repeatable without a manually prepared fixture.
Only recognized saved-filter properties and text-valued field filters enter the
ordinary transfer file. Unknown and credential-named properties are counted as
omitted and cause their entire filter to be excluded, since a future property
could change the search. An imported file containing such a filter is rejected
before staging. A malformed station
reference cannot turn a station-specific filter into an all-stations filter.
If a recognized filter value has the wrong type, export omits the filter and
import rejects the file instead of silently widening that filter. A/B tests
cover malformed band and profile values alongside a valid filter.
Station and DXCC numeric filter values must also be whole, non-negative
numbers within the range supported by the logbook model; fractional and
out-of-range values are rejected instead of being rounded or truncated.

Some data in the log database is tied to that log, not just to the app's
settings. Award claims are exported with QSO UUIDs instead of local row IDs.
Files containing claims use transfer format version 2, so the earlier version-1
reader rejects them rather than silently ignoring the claims. Files without
claims retain version 1. This describes the format reader in this worktree;
the 1.17.85 release does not contain this settings-transfer implementation.
Import preserves an existing claim with the same ID and skips and reports a
claim if any referenced QSO is missing or deleted in the destination. An
export containing a claim with an unavailable QSO reference fails explicitly.
Import appends inside a database savepoint and preserves the original JSON of
existing claims, including fields introduced by another application version.
QSO records themselves are not included in the settings transfer. When the
destination has independently created UUIDs, a reference can be associated
only after the operator reviews and selects an identified candidate.
`activation.session` remains excluded because it can contain a
station profile ID and references to its original log and session history.
A synthetic A/B test verifies that importing settings leaves a destination
session unchanged and does not add a session to a destination log without one;
it checks database state, not the live activation controller. The settings
window identifies sessions and local API keys as excluded from the transfer.
An isolated offscreen macOS run opened the actual settings window in Italian
and English; both notice texts were visible in captures of the window body.
Malformed persisted QSO references stop the export instead of being silently
discarded from the saved claim.
Per-award confirmation preferences are transferred only when their service
names are supported; unknown values are counted and omitted on export and
rejected on import. An explicit selection of no services is preserved.
An A/B test creates the same contact independently in two logs: the row number
can point to another contact, while independently created QSO UUIDs differ.
Matching must therefore handle missing and ambiguous identities explicitly;
neither a row number nor an assumed matching UUID is sufficient on its own.
The file includes those identifying QSO fields for claims when complete; they
are ordinary, unencrypted settings-file content and should be treated as log
information. The import preview can show possible candidates using exact
station callsign, contacted callsign, UTC date and time, band, mode and submode.
It shows the number of matches and does not associate them automatically.
Older files without these optional details remain readable. A synthetic A/B
test covers missing fields, distinct stations, different times, duplicate
candidates and deleted contacts.
The candidate limit is applied after restricting to the QSO's UTC day, so many
contacts with the same callsign on other dates do not hide a match. A test uses
more than 1000 unrelated contacts and an offset timestamp crossing midnight.
The staged-import core can accept explicit
source-to-destination UUID approvals and rechecks every chosen contact before
writing anything; changing or deleting a selected contact leaves the import
pending. A synthetic test covers an unapproved suggestion, a changed contact,
and a successful retry. The review interface displays unmatched QSO references
in pages of ten and keeps selections when the operator changes page. All choices
start as "do not associate". The search stops with an explicit error if a
single callsign has more than 1000 contacts on the same UTC day. Selected
candidates are rechecked when staging and again at startup. References without
an explicit choice are not associated; their claims remain unimported and are
reported. In a silent
isolated macOS application A/B run, the default selection produced zero claims
after restart, and choosing the synthetic candidate produced one claim linked
to the target QSO; both SQLite databases passed integrity_check. An offscreen
capture with a populated list was also inspected at 960 x 720. Windows and
Linux runtime behaviour remains unverified.
Another offscreen UI probe selected entries on two pages and verified the first
selection was restored after navigating back. A database A/B test exported,
reviewed and imported one claim with 101 independently identified contacts.
A separate ambiguity test verifies that 32 matching candidates remain
available and that only the explicitly selected QSO is imported.

Custom callsign lists include their offline snapshots. Original source paths
are omitted because they are specific to the source computer. Import merges
new list IDs into the destination manifest and preserves lists whose IDs are
already present; the operator can choose a local source file for later updates.
The list settings now provide that choice explicitly, preserving the list ID,
enabled state and column mapping. A failed replacement leaves its offline copy
unchanged. When several imported lists share a snapshot, updating or removing
one no longer removes the copy still used by another. Synthetic A/B controller
tests cover both operations and reopening; an offscreen QML test chooses a
replacement and checks that Reload changes from disabled to enabled.
Snapshot names are content-derived and the transfer checks their contents.
Shared snapshots count once towards the archive size limit, even when several
lists use them. A local A/B test verifies that shared data below the limit is
exported while distinct data above the limit is rejected without changing the
original settings document.
Before writing other resources, import checks the incoming and destination
manifests, referenced snapshots and list limits. A local A/B test verifies that
an invalid destination manifest leaves an unrelated voice recording unwritten,
and that correcting the manifest permits the import. Later I/O failures can
still leave earlier resources in place, as described above.
Non-list resource destinations are also checked for symbolic links and
unreadable or non-file targets before any resource is written, then checked
again during import. A/B tests cover a conflicting directory and, on POSIX,
a symbolic link followed by a successful retry. This is not a global atomicity
guarantee if the filesystem changes or a later write fails.
List option types are validated before export and import; nested objects in
fields intended for simple encoding, separator, header or column selections
are rejected rather than copied into the unprotected transfer file.
Unknown list fields and options cause an explicit export or import error rather
than silently changing how a list is interpreted. Imported portable manifests
must not contain an original machine's source path; existing destination list
entries, including fields from a newer version, are preserved.
An isolated macOS application A/B test stages a synthetic list import and checks
the actual lookup after restart. A new list is searchable; when the destination
already has a different list with the same ID, the local list stays searchable
and the incoming list does not replace it. The explicit test data root is used
by the list controller, preventing this test from reading the user's lists.
This does not establish native Windows or Linux behavior.

Other database values such as synchronization cursors, download results, and
cloud revision checkpoints describe operational history and must not be copied
as if they were preferences. Pending-upload journals for Club Log, CRX,
HRDLog, LoTW and Wavelog remain local to the original log. Service credentials
can be transferred separately using the optional protected credential export;
the Cloud session requires signing in again.
The active contest-window state and its pre-contest window snapshot also stay
local: they belong to the current session, not the transferred contest layout.
A synthetic A/B test verifies that the board layout transfers while these four
transient values remain unchanged, including for a modified legacy file.
When export is initiated during a contest, the normal dashboard's saved
pre-contest hidden and detached panel lists are exported instead of the
temporary contest arrangement. If either saved list is missing or invalid,
that list is omitted rather than replacing the destination's layout. A
synthetic A/B test covers active, inactive and incomplete source state.
The settings window explicitly flushes current dashboard properties, both
board layouts, and contest transition state before export. An isolated macOS application A/B test
opens the contest desk in one case, leaves it closed in the other, immediately
exports through the settings-window handler and verifies that the normal panel
lists, lock preference, and the two board orders appear in both files. This is not a complete audit of deferred writes in
all other QML settings categories.
Logbook preference changes are persisted per field as they happen, including
the saved-filter map. An isolated macOS A/B test exported immediately
after changing hidden columns, column width and a saved filter, with the
logbook both docked and detached. Before the fix the hidden-columns value was
missing; after it, both cases exported the expected values. The separate
two-log saved-filter profile UUID round trip also passed after this change.
That export-only test was insufficient: a later two-view test showed that an
older live view could overwrite the local preferences on shutdown. Live
logbook views now exchange changes to their shared preference fields. A silent
macOS application A/B test edits different fields in each view, swaps which
view performs each edit, checks the export and the local settings after exit,
and reopens the application to verify the values in the logbook. Both cases
pass after the synchronization change.
The New QSO queue visibility and the DXCC name/prefix ordering are also saved
at the time of the user's change. Separate isolated macOS application A/B
tests seeded the opposite value, changed it and immediately exported: both
tests reproduced stale values before the respective fixes and exported both
choices correctly afterwards. These tests inspect the transfer file; they do
not establish cross-platform runtime behaviour.
The same deferred-write issue was reproduced for the Band Map band and the
contest ESM preference. Their components now persist edits per property,
alongside the Decodium panel split and ordering, CW skimmer view, QSL planner,
contest multipliers, and normal/contest cluster columns and widths. Isolated
macOS application A/B probes exported two opposite sets immediately after the
edits; the normal-cluster probe also verified that contest columns remained
unchanged. The Band Map, Decodium, CW and planner probe additionally inspected
the source settings after process exit. These synthetic tests do not establish
Windows or Linux runtime behaviour.
A later concurrent-view A/B check found stale values could still be written on
shutdown by the other cluster or panel instance. Live normal and contest views
now synchronize their cluster columns, Band Map, Decodium split/order and CW
skimmer preferences. In isolated macOS application tests both edit orders
passed, with the exported values and local values after process exit checked.
The same two-view A/B probe checked map night opacity; both edit orders passed
without an additional synchronization change.
Another isolated macOS A/B probe changed map night opacity and detached-window
sizes immediately before export. Before the fix the map opacity and detached
logbook width were stale. Export now snapshots open detached panels and the
cluster, rotor, statistics, cards, chat, pop-out logbook and contest windows.
The probe checks both map opacity and rotor night mode in portable settings,
and logbook, cluster and rotor sizes in the device section. A separate A/B
probe checks the other five window widths in the device section; it reproduced
the stale-width failure before the fix. Geometry is hardware-specific and is
still subject to the existing device-review import flow. These are offscreen
macOS checks, not tests of monitor placement or Windows/Linux window managers.
When a saved window position comes from a different monitor arrangement, the
startup placement check now requires an accessible portion of its title bar;
a visible strip of the window body alone is insufficient. A QML A/B test
reproduced the inaccessible-title case before the change, then checked recovery,
an absent screen, no available screens, and preservation of valid positions on
two other simulated monitors. A separate offscreen macOS application test
started with local settings at an ordinary position and far outside the display;
the first stayed in place and the second was brought back. This test seeds local
settings as a stand-in for imported device values. A later isolated macOS A/B
test generated a transfer containing an off-screen position, staged it using
the real import mechanism and started the application. With device import off,
the destination position remained unchanged; with it on, the imported
position was recovered to the available display. A portable colour change and
the removal of the pending import confirmed that the staged import completed in
both cases. This uses synthetic geometry and does not test physical monitors.
The UDP incoming balloon's saved screen position is device-specific. A macOS
application A/B test set two synthetic positions through the same save helper
used on drag release, then exported immediately. Before the fix the old X
coordinate was exported; after it, both coordinates and the presence flag were
in the device section, with the X coordinate absent from portable settings.
This verifies the save helper and transfer data, not a physical mouse drag or
the placement of the balloon on multiple monitors.
A further isolated macOS application A/B test staged a transfer with a balloon
position on a missing synthetic monitor. With device import disabled it kept
the destination position; with device import enabled it retained the imported
coordinate and displayed the balloon inside the available offscreen display.
It also verified that a portable preference was applied and the pending import
was cleared. That test triggers the notification through a QML test probe.
A separate application A/B test now sends a synthetic WSJT-X LoggedADIF UDP
datagram over loopback after the staged import. It verifies the balloon becomes
visible inside the offscreen display, the opted-out local position or opted-in
missing-monitor position is retained as appropriate, and the synthetic QSO is
logged once. No external service, radio or physical display was used.
The last update-check timestamp remains local so that the destination schedules
its own check; the automatic-update and skipped-version preferences travel.
QSL explicit-retry history is also excluded: it refers to the source log and
individual QSO IDs. A destination's existing retry history is preserved.

The current activity report filter (`activity_report_v1` and, for extended
filters, `activity_report_v2`) is transferred as one validated definition;
the two database entries are updated together when needed. Named saved reports
are transferred by UUID; an existing destination definition with the same UUID
is kept and reported. The report import is retriable and bounded to 1000 items.
Contest comparison goals are transferred by contest and UTC period; existing
destination goals are kept and the destination generation advances when new
goals are added. Current DX campaign definitions are transferred using station
profile UUIDs; an existing campaign with the same UUID is preserved and
reported. Historical campaign revisions remain in the original log backup.
Saved QSL paper-route costs are transferred and existing destination costs are
preserved. QSL planner selections are transferred per profile UUID and award
account key; an existing selection for the same profile/account is preserved.

The current tests use temporary settings, databases and synthetic resources.
They cover classification, staged import, identity checks, conflicting resources
and selected A/B round trips. macOS has also been checked with isolated app
instances. Windows and Linux execution and a complete settings inventory remain
to be verified before describing the transfer as complete.
The settings suite checks the literal QML Settings categories against the
transfer classification and includes a synthetic unclassified category as a
negative case. This catches new unclassified categories; it is not a complete
inventory of dynamically generated keys or database-backed settings. A
separate source inventory enumerates the currently declared QML Settings
properties, compares them with an explicit reviewed list and checks each one's
portable, device or transient classification. It covers the present simple
declarations and representative dynamic board/panel categories, not arbitrary
future QML syntax or properties written through other APIs. It also
has a synthetic A/B round trip for the two dynamically selected contest and
main board categories, verifying their layout preferences and the separate
opt-in classification of detached-window coordinates. This checks stored values,
not the rendered layout or native platform window placement. It also
checks literal keys written through direct C++ `QSettings().setValue` calls
and slash-separated `QStringLiteral` or `QLatin1String` keys written through locally declared
QSettings variables, with explicitly excluded operational state listed
separately. This text-based inventory does not cover every grouped, indirect
or dynamically formed key. A separate inventory test reviews literal C++
`beginGroup` names in source and header files and checks representative
portable, device, sensitive and log-local group members. Dynamic group names
and indirectly constructed fields still require separate review.
Another bounded source check inventories dynamic `setValue` keys whose literal
root is followed by concatenation or `arg()`. It checks the reviewed roots and
their representative classifications, and uses an unreviewed synthetic root
as a negative case. Expressions without a literal root and settings written
through other APIs remain outside this check.
Another bounded source check resolves simple C++ string constants used through
`QLatin1String` or `QString::fromLatin1` when saving settings. It verifies the
card design is portable and radio profiles and their selection are device
settings; a synthetic new constant requires review. It does not resolve values
declared in other files or arbitrary expressions.
Another source inventory checks literal `LogDatabase::setting` and
`setSetting` calls against reviewed transferable or log-local keys. An A/B
test transfers a preference between synthetic logs and verifies that the
source's LoTW cursors, backup paths, QSL result and Cloud synchronization
metadata are neither exported nor substituted for destination values. This
inventory does not cover dynamically constructed keys or direct SQL writes.
The same A/B transfer also checks synthetic eQSL and QRZ confirmation cursors,
results and retry flags for both general accounts and profile-specific keys:
source values stay out of the export and destination values remain intact.
Another source check resolves literal `constexpr` character-pointer keys used
with the database settings API. It identifies `activation.session` and
`solar.history` as log-local state. An A/B import test verifies that neither
value is exported or replaces the destination's corresponding data. Keys
computed at runtime and direct SQL writes still require separate review.
The direct SQL users of `app_setting` are tracked by source file so a new
writer triggers a review. A/B tests also keep contest handoff state and
band-serial event bindings in their original logs. The contest goal generation
stays local when no goals are imported; importing goals advances the destination
generation as described above. The source-file check cannot detect a new key
added inside an already reviewed file.
A separate A/B test creates VOACAP preferences through the real solar
controller, exports them and constructs a fresh controller after import. It
checks the dynamically generated mode, power, gain, noise and enabled keys as
well as the refresh interval; automatic downloads are disabled in the fixture.
Another A/B inventory extracts the color categories from the log controller's
actual defaults and round-trips the foreground, background and enable flags
for each one, while keeping window placement local. This verifies stored
preferences, not their rendered appearance in the log window.
An A/B inventory test also extracts the literal fields from the actual radio
profile capture function and checks that every one survives export and import.
It detects additions written in that form; it cannot detect fields constructed
dynamically or prove compatibility with native Windows or Linux devices.
The station-profile A/B test verifies every currently portable field through
JSON and a destination database while retaining the destination's default
profile. A separate bounded source inventory partitions the profile's current
scalar fields into portable and local or derived fields; a synthetic new field
checks that it requires review. This scan does not recognize arbitrary future
C++ types and does not prove that other database tables contain no preferences.
An additional test opens a freshly migrated log and inventories its actual
SQLite tables against reviewed profile/mixed and log-local groups. A synthetic
new table is detected as requiring review. This guards additions to the fresh
schema; it does not inspect every column or detect tables created later by
optional features, nor does the classification itself prove transfer coverage.
An additional silent macOS arm64 run passed the credentials, cloudsettings,
newqsofields, stationprofile, qslcontroller and clustercontroller CTest targets
(6/6). The normal cloudsettings run still skips the optional UI-conflict fixture;
this integrated run does not establish native Windows or Linux behaviour.
A later silent macOS arm64 run rebuilt and passed these six targets plus
calllists and windowmirror (8/8 CTest targets). Platform-specific and optional
test skips inside those targets still apply.
A subsequent rebuild after the voice-review changes passed cloudsettings,
stationprofile, qslcontroller, clustercontroller and voicekeyertransfer (5/5
CTest targets), plus the focused radio-profile A/B tests. Individual optional
and platform-specific skips still apply; no physical radio was exercised.
On macOS arm64 with Qt 6.12.1, the settings suite was also run with both optional
fixtures supplied: 70 passed, none skipped. A standalone QtCore Settings QML
component generated the synthetic saved filter, and the conflict fixture
prepared an isolated database and pending import. This run alone did not open
the application UI or test Windows or Linux.
An additional macOS test performs an INI → JSON → native plist → JSON → INI
round trip, including Unicode, string lists, binary and nested values, and a
64-bit integer above JavaScript's exact integer range. This checks two Qt
storage formats on macOS; it is not a native Windows or Linux execution test.

On macOS, an isolated and silent application run also exercised staging and
cancellation from the settings window. A separate restart test staged Italian
as the imported interface language and verified that the first restarted window
was displayed in Italian. The source and destination of these checks were
temporary files and a synthetic log; no user credentials or radio were used.
An isolated A/B interface check also confirmed that a valid activity report
allows preview and staging, whereas an invalid report is rejected at preview.
The Italian transfer-page messages were checked in the compiled Qt translation
and in the separate offscreen settings-window capture (`review-it-2.png`). The
preview controls and explanatory text were visible at the tested window size.
An isolated offscreen application A/B probe opened settings preview with zero
and one synthetic award claim. QML reported the correct counts and a visible
Italian warning in both cases. The capture also produced separate images for
the top-level windows: inspection of the settings-window images confirmed the
count and warning were readable at the tested 960-by-720 window size.
The newer preview additionally distinguishes ready, existing and unmatched
claims and lists up to five unmatched award names and claim IDs. A second
offscreen A/B capture verified that the list is visible for a missing synthetic
QSO and absent when the synthetic claim is ready.
An isolated A/B test also rejected export to the open log, its WAL and a
symbolic link to the log while allowing a separate JSON file; SQLite integrity
and the resulting JSON were checked afterwards.
Exports of settings and protected credentials also reject every log recorded in
the local log library, including SQLite sidecars and filesystem aliases. A
separate isolated macOS application check rejected a second, closed log, its
WAL and a symlink while saving a separate JSON file; both log databases passed
SQLite integrity_check. A simulated keychain A/B test covered the same closed
log protection for credential export. An unreadable settings store causes this
check to reject the export rather than assume the library is empty.

A subsequent silent macOS arm64 run of `tst_cloudsettings` passed 133 tests
with no skips. It supplied a freshly compiled Italian translation, an isolated
synthetic profile-conflict fixture, and existing local CTY.DAT and Club Log XML
files for the optional country-resource checks. The conflict fixture prepares
pending data; this run alone does not demonstrate a manual UI review. It does
not establish native Windows or Linux behaviour or whole-import atomicity.

An in-process failure when committing the log now also restores the portable
and device settings present before they were applied. A simulated deferred
SQLite constraint makes the final savepoint release fail after settings were
synced: before the change the imported theme remained, while after it the old
theme survived a settings reopen, the profile was rolled back and the pending
import could be retried successfully. The complete settings suite then passed
134 tests with no skips on macOS arm64. Restoration is best effort if the
settings store itself cannot be written; interruptions across stores remain
outside this guarantee.
The same commit-failure A/B test was extended to a proposed API port and a
voice recording. Before the follow-up fix the proposed port remained after
failure; afterwards it is removed, the voice review warning remains and the
new recording is removed. A successful retry restores the proposal and the
recording, and clears the review warning. The full suite again passed 134 tests
with no skips on macOS arm64.
The simulated failure/retry additionally covers the pending N1MM, UDP,
DecoLink and HamHub device proposals. Newly created proposals are removed
after the failed commit, an existing UDP-forward proposal is retained, and
the new proposals appear on retry. The full suite again passed 134 tests on
macOS arm64; no actual listener or radio was opened by this test.
The persisted selection-recovery record now also saves pre-existing pending
network and Wavelog-review proposals before device settings are applied. A
simulated interrupted restart removes a newly introduced API proposal and
restores an earlier UDP proposal; an old recovery record without this field
leaves proposals unchanged. An unexpected recovery key is rejected before
settings are changed. The A/B baseline retained the unwanted API proposal;
the corrected version and the full 134-test suite pass on macOS arm64. This
simulates persisted interruption state, not a process kill at every write
boundary, and does not make the entire multi-store import atomic.
An additional offscreen application A/B test started the actual macOS app
with an isolated, preconstructed interrupted state. Both a matching log and a
different log retained an unintended API proposal without the recovery code;
with it, both remove that proposal and restore the old UDP proposal. The
matching log retries the import and the different log keeps it pending. This
exercises startup in a separate process, but the interruption itself was
constructed in advance rather than produced by killing an importing process.
A separate offscreen macOS A/B test now kills the actual importing process:
an isolated SQLite reader holds a read lock in DELETE journal mode, blocking
the import's commit after its API proposal and recovery record reach disk.
The test kills the application, verifies the profile transaction rolled back,
starts with a different temporary log to inspect recovery and then starts with
the intended log to complete the retry. Without the recovery change the API
proposal remained after the first restart; with it the earlier UDP proposal is
retained, the incomplete proposal is removed and the retry succeeds. This
checks one controlled interruption point, not all write boundaries or WAL mode.
That real process-kill test was extended to a general preference: without a
settings snapshot the imported theme remained when the application restarted on
the wrong log; with the change, the local theme is restored and the intended
log can subsequently complete the retry. Portable and device settings are
saved in a temporary recovery record in the same local settings store before
application. Keys classified as credentials and the separate voice safety
markers are excluded; the recovery record itself is not part of an export.
An invalid recovery record that names a credential key is rejected. The full
settings suite passed 134 tests on macOS arm64. Like the earlier selection
recovery, this snapshot assumes another instance does not change the same
settings between interruption and recovery; cross-process concurrency and
interruptions at other boundaries remain unverified.
Recovery now records only the settings involved in the transfer, its derived
radio-profile values and device safety switches. In an actual process-kill
A/B test, an independent change to the interface language made after the kill
was lost with the previous broad snapshot, and was retained with the targeted
snapshot while the imported theme was rolled back and the retry succeeded.
Changes to the same setting from multiple instances remain a conflict; this
test does not establish a general cross-process transaction.
The eight related local CTest targets (credentials, new-QSO fields, settings,
station profiles, QSL, cluster, call lists and window mirror) also passed on
macOS arm64; the settings test was subsequently rerun with all optional
fixtures and passed 134 cases without skips.
A further macOS A/B test writes the same interrupted-recovery fixture to an
INI file and to a native plist, closes and reopens each, and compares the
recovered values. Both restore a previous theme, remove an imported-only
port, retain an unrelated language and a synthetic credential setting, and
restore the prior UDP proposal. This is a settings-store test, not a system
keychain or native Windows/Linux test. The complete settings suite passed 135
cases without skips after this addition.
For existing cluster source lists, the recovery record now stores only IDs of
sources added by the pending import, rather than copying the local JSON which
may contain login commands. Recovery removes those added IDs while retaining
the existing source objects and their commands. A real process-kill A/B test
confirmed that a synthetic local password command was previously present in
the snapshot and is now absent, the local command survives recovery and the
source is added on retry. This addresses cluster-source data specifically; it
does not prove that every possible legacy structured setting is secret-free.
Recovery preflight also inspects the existing values of settings being changed,
including JSON-encoded values, for sensitive fields and credential-bearing
URLs. If detected, that local value is preserved and reported as kept rather
than copied into the recovery record; importing the remaining settings can
continue. For a sensitive local radio-profile list the incoming radio fields
are deferred as well. A synthetic A/B test forces a log commit failure and
verifies that a password-bearing legacy radio profile was previously copied
into the snapshot, is now absent, and the original profile remains unchanged;
the other station data can be imported. A later clean radio profile permits
the incoming radio to be imported on retry. Detection is based on recognized
field names and URL structure and cannot identify arbitrary secrets embedded
in unrelated free text. The complete macOS settings suite passed 136 cases
without skips. At that stage the deferred radio profile was not automatically
migrated; the later refinement below addresses supported explicit profiles.
For a recognized, explicitly listed incoming radio profile and a valid local
radio list, the later implementation no longer defers that import. It journals
only the IDs of newly added radios, keeping the original local radio objects
and their sensitive fields out of the recovery record. An A/B test verifies
that the prior implementation deferred the radio, while the updated one
imports it without duplicating a synthetic password. A separate real macOS
process-kill test verifies recovery of the original radio followed by a
successful retry. Legacy individual radio fields and malformed local profile
lists still used the earlier conservative deferral when sensitive data was
detected. The full settings suite passed 136 cases without skips.
The legacy individual radio fields are now normalized before determining
which profile IDs need recovery, using the same conversion as import. A/B
testing shows the old path deferred a synthetic legacy radio, whereas the new
path imports it while preserving the sensitive local list. An isolated macOS
process-kill test also recovered and retried both explicit and legacy radio
profiles without placing the synthetic secret in the recovery snapshot. The
full settings suite passed 137 cases without skips. A malformed local profile
list still uses conservative deferral when sensitive data is detected.
An unreadable, nonempty radio-profile JSON value is now also conservatively
excluded from the recovery snapshot even when its truncated contents cannot be
parsed for secret fields. An A/B test forced a failed commit: the old path
copied the synthetic truncated value, while the new path retained it only at
its original setting and reported the radio list as kept. An isolated app
startup A/B check confirms an import with kept items is reported as a warning,
whereas a complete import retains a success message. The full settings suite
passed 138 cases without skips on macOS arm64. The malformed list still needs
operator recovery; the message does not claim that its radios were imported.
For an unreadable local radio list, valid incoming radio profiles are now kept
as a local, inactive review candidate. The CAT settings page shows their names
and offers an explicit action to use them. That action preserves the unreadable
original in the same local settings store, refuses to overwrite a different
existing recovery copy, disables automatic CAT/keyer startup and asks for a
restart. The original is classified sensitive and excluded from settings
export; the candidate is also excluded from further exports. A synthetic A/B
test showed that the previous import discarded the candidate, while the new
path retains it. Tests reject a malformed candidate, a conflicting recovery
copy and an occupied recovery lock. An isolated macOS application test drove
the settings-page action and restart and checked the preserved original,
selected imported profile and disabled radio. This is not a Windows/Linux
execution or physical-radio test; the local recovery copy can contain whatever
data was already present in the damaged settings and is not encrypted by this
feature.
The explicit radio recovery now syncs the saved original and disables CAT,
automatic keying, shared CAT and LAN exposure before replacing the active
profile. This ordering avoids depending on a native settings store writing
several keys as one transaction; after a later write error the code keeps
automatic access disabled. An A/B test started with shared CAT enabled: the
previous recovery left it enabled, while the updated recovery disables it.
The isolated macOS application recovery and restart test passed again. The
individual-write failure ordering has not been exercised on native Windows.
An additional A/B test imports two different radio candidates before recovery:
the first remains available, the second is reported as kept rather than
silently replacing it, and the original unreadable value is unchanged. The
same test verifies that neither the local recovery copy nor the pending
candidate enters Cloud settings or a plain settings export. The full macOS
settings suite passed 139 cases without skips. At that stage only the first
candidate was available; the refinement below addresses distinct radios.
Distinct pending radio profiles from later imports are now merged by ID.
Existing profiles win on an ID conflict, which is reported, and a malformed
pending list is preserved instead of overwritten. A/B tests show that the old
path kept one profile while the new path retains both distinct profiles;
repeating the import adds no duplicates. An isolated macOS application test
imported two candidates, displayed both names, accepted them through Setup and
verified both after restart. Conflicting definitions with the same ID are not
both retained: at that stage the original remained and the conflict was reported.
The newer path retains a differing definition with the same ID as an
alternative profile with a deterministic new ID and a visible suffix. The
operator sees both names in the recovery page and can select a radio after
restart; automatic CAT remains disabled. The A/B baseline retained only two
profiles, while the new path retained all three and did not add duplicates on
repeat import. An offscreen macOS application test displayed the three names
and verified them after the user action and restart. A pre-existing conflict
with the generated alternate ID is still preserved and reported rather than
overwritten. The full settings suite passed 139 cases without skips.
The same alternative-profile merge now applies to a valid local radio list,
not only to the recovery candidate. The existing active radio and unknown
newer local fields are retained; an incoming profile with different supported
fields is kept as an alternative, while a profile differing only in unknown
local fields does not create a duplicate. The A/B baseline discarded the
conflicting incoming definition; the new path retains it and remains
idempotent. Isolated macOS application tests covered portable-only and
device-inclusive imports, and process-kill recovery with both explicit and
legacy radios, including a sensitive local field. The settings suite passed
139 cases, and the radio-controller suite passed 30 cases; no physical radio
was used.
An additional A/B test uncovered that the radio controller previously
overwrote a malformed local profile list with a new default profile at startup.
It now preserves malformed JSON, entries without IDs and duplicate IDs, keeps
profile editing disabled and displays a recovery warning. A valid list still
supports creating a profile. The A/B baseline replaced a synthetic malformed
list; the fixed model retained it. An isolated offscreen application startup
also retained the original value and emitted the warning. The macOS radio
controller suite passed 29 cases; its simulated CAT tests emitted rigctld
process-shutdown warnings, and no physical radio was exercised. A subsequent
offscreen A/B application test opened the actual CAT settings page with a
malformed and a valid list. It observed the warning and disabled profile
controls only for the malformed case, while preserving the original values.
This verifies QML state, not the visual layout or accessibility.
When a radio list is unreadable, automatic CAT, shared CAT and keyer startup
are now suppressed for that run without changing the saved preferences. A/B
testing with a loopback CAT server showed a connection attempt before the
change and none afterwards; it also checked the shared listener and synthetic
keyer. An isolated app startup likewise made no connection while preserving
the original enabled setting. The macOS radio suite passed 31 cases. Explicit
operator actions and the restored-profile restart remain separate; this is not
a physical-radio test.

A simulated Windows-to-macOS radio-profile A/B test now checks the actual
radio controller with COM9 and COM10 as foreign device paths. With device
settings excluded, the foreign radio is absent; with them included, its paths
are retained for review, while the existing local radio remains selected and
CAT, the keyer and the shared listener stay off. A portable theme is imported
in both cases. The full macOS radio-controller suite passed 32 cases; some
existing simulated CAT cases reported rigctld shutdown warnings. This does
not verify Windows itself or a physical radio.

A separate macOS A/B test uses the real rotor controller and two synthetic
loopback servers. Excluding device settings preserves and connects the enabled
local rotor; including them imports the other endpoint with the rotor disabled
and no connection to either server. Explicitly enabling it then connects to
the imported endpoint. The test uses no physical rotor and does not establish
native Windows or Linux behaviour.
