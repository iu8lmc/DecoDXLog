# DecoDXLog 1.17.71

## English

This desktop update extends station control, awards, QSL planning and logbook safety.

- **Two radios and rotors:** route cluster spots and optional band changes by band, select radio or rotor manually, and configure a second rotor with per-band offsets. Automatic rotor pointing is opt-in. Routed tuning checks the selected CAT connection for receive state and reports when it cannot confirm it. Follow DX respects assigned rotor rules.
- **DXCC information:** CTY.DAT is updated automatically and used as the primary country-file source, with CTY.CSV providing DXCC numbers. Callbook and country-file disagreements can be reviewed. Manual DXCC, CQ and ITU overrides remain available.
- **Credentials and Club Log:** keystore reads have a timeout and ignore late replies after a retry. The CTY XML updater distinguishes credential access from download and limits the download time. Stored credentials remain in the system keystore.
- **Awards and QSL:** VUCC review supports alternatives, working lists and operating-location checks. QSL planning distinguishes requested, queued and sent states and supports editable routing costs. Award previews and exports remain subject to operator and official-programme review.
- **DX campaigns and Cloud:** review local and remote campaign details when they conflict and choose a version after a remote recheck. Campaign sync uses revision preconditions. Cloud credential imports and remote QSO deletions have explicit review paths, and conflict history can be inspected.
- **Logbook and extensions:** import journals and guarded undo, event-journal access, scoped API credentials and replay protection have been extended. Satellite entry validates TX band and frequency; tracker information and local rover tools provide additional review options.
- **Contest, OCR and reporting:** includes ARRL 10-Meter provisional review, typed custom fields and reports, local OCR transcription history, and radio-net session improvements.

The roadmap remains in progress. Some previews, satellite workflows, contest features and Cloud conflict cases require further verification. CAT receive-state reporting depends on the connected radio or bridge and does not replace a station interlock. The second DecoRotor connection currently requires a token-free endpoint. The new multi-radio and rotor paths were exercised with simulators; verify them with your station hardware.

## Italiano

Questo aggiornamento desktop estende il controllo della stazione, i diplomi, la pianificazione QSL e la sicurezza del log.

- **Due radio e rotori:** instradamento degli spot e, facoltativamente, dei cambi banda per banda, scelta manuale della radio o del rotore e configurazione di un secondo rotore con offset per banda. Il puntamento automatico è facoltativo. La sintonia instradata controlla lo stato di ricezione tramite il CAT selezionato e segnala quando non può confermarlo. Follow DX rispetta le assegnazioni dei rotori.
- **Informazioni DXCC:** CTY.DAT viene aggiornato automaticamente ed è la fonte primaria dei country file; CTY.CSV fornisce i numeri DXCC. Le differenze con il callbook possono essere esaminate. Restano disponibili le scelte manuali di DXCC, zona CQ e zona ITU.
- **Credenziali e Club Log:** le letture del portachiavi hanno un limite di tempo e ignorano le risposte tardive dopo un nuovo tentativo. L'aggiornamento CTY XML distingue la lettura della credenziale dal download e limita la durata dello scaricamento. Le credenziali restano nel portachiavi di sistema.
- **Diplomi e QSL:** la revisione VUCC supporta alternative, liste di lavoro e controlli sulla posizione operativa. La pianificazione QSL distingue gli stati richiesto, in coda e inviato e consente di modificare i costi delle spedizioni. Anteprime ed esportazioni richiedono la verifica dell'operatore e del programma ufficiale.
- **Campagne DX e Cloud:** confronto tra campagne locali e remote in conflitto, con scelta della versione dopo una nuova verifica remota. La sincronizzazione usa controlli sulle revisioni. Sono presenti percorsi espliciti per rivedere l'importazione delle credenziali e le cancellazioni remote dei QSO, oltre alla consultazione dello storico dei conflitti.
- **Logbook ed estensioni:** ampliati il registro delle importazioni con annullamento controllato, l'accesso al registro eventi, le credenziali API con permessi specifici e la protezione dalle ripetizioni. L'inserimento satellite controlla la coerenza tra banda e frequenza TX; informazioni del tracker e strumenti rover locali offrono ulteriori possibilità di revisione.
- **Contest, OCR e rapporti:** comprende la revisione preliminare ARRL 10-Meter, campi personalizzati tipizzati e rapporti, storico delle trascrizioni OCR locali e miglioramenti alle sessioni radio-net.

La roadmap è ancora in corso. Alcune anteprime, funzioni satellite e contest e alcuni conflitti Cloud richiedono ulteriori verifiche. La segnalazione RX via CAT dipende dalla radio o dal collegamento e non sostituisce un interblocco di stazione. Il secondo collegamento DecoRotor richiede attualmente un endpoint senza token. I nuovi percorsi multi-radio e rotori sono stati provati con simulatori; verificare il funzionamento con gli apparati della propria stazione.
