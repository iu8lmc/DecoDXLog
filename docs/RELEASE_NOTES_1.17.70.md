# DecoDXLog 1.17.70

## English

This desktop update improves manual logging, DXCC and zone selection, award data and cluster spotting.

- **Force DXCC:** choose an entity for an individual QSO when the callsign is ambiguous or the station is operating elsewhere. State, CQ and ITU zones remain editable; unknown zones can be left empty. Check the actual operating location before using the contact for awards.
- **CTY.DAT comparison:** optionally load an AD1C CTY.DAT file in Setup → DXCC entities. Force DXCC compares its proposals with CTY.CSV, shows each source and version, and lets the operator select a source explicitly. CTY.CSV remains the DXCC-number reference; incompatible or incomplete DAT files are rejected. No DAT file is bundled.
- **Zone suggestions:** distinguish exact-callsign exceptions, prefix exceptions and entity defaults. Applying suggested CQ/ITU zones is optional; choosing another DXCC does not automatically transfer a different entity's suggestion.
- **LoTW and award location:** a LoTW confirmation download can fill a missing State from the returned QSO, including on already confirmed contacts, without overwriting an existing State. This also helps prefecture-based statistics such as WAJA when LoTW supplies the relevant state field.
- **QSO details:** the provenance panel scrolls and wraps long entries more reliably, and the latest inferred State can be confirmed from its provenance entry.
- **Manual QSO time:** UTC date and start time refresh when manual entry begins after idle. An operator's manual date or time edit is retained; historical entry remains separate.
- **Callsign information:** show available LoTW and eQSL indications and QRZ/HamQTH profile availability during entry. Dim labels mean the information is unavailable, not that a station does not use the service. CRX and HRDLog status is not inferred.
- **Cluster:** allow longer special-event callsigns when submitting spots while preserving the existing decode checks. A lookup edge case for slash-only calls is also guarded.

Award results are local statistics, not official credit. Country files and callbook indications are suggestions; verify the station's location, zones and confirmation evidence. CTY.DAT is an optional additional source and must be installed separately.

## Italiano

Questo aggiornamento desktop migliora l'inserimento manuale, la scelta di DXCC e zone, i dati per i diplomi e l'invio degli spot.

- **Force DXCC:** scelta dell'entità per un singolo QSO quando il nominativo è ambiguo o la stazione opera da un'altra località. Stato, zona CQ e zona ITU restano modificabili; le zone sconosciute possono rimanere vuote. Verificare la posizione effettiva prima di usare il contatto per i diplomi.
- **Confronto CTY.DAT:** è possibile caricare un file AD1C CTY.DAT in Setup → DXCC entities. Force DXCC confronta le sue proposte con CTY.CSV, mostra fonte e versione e consente all'operatore di scegliere esplicitamente. CTY.CSV resta il riferimento per i numeri DXCC; i DAT incompleti o incompatibili sono rifiutati. Nessun DAT è incluso nel pacchetto.
- **Suggerimenti di zona:** distinzione tra eccezioni per nominativo esatto, prefisso e valori generali dell'entità. L'applicazione delle zone CQ/ITU è facoltativa; scegliendo un altro DXCC non viene trasferito automaticamente il suggerimento di un'entità diversa.
- **LoTW e posizione per i diplomi:** lo scaricamento delle conferme LoTW può completare uno State mancante con il dato restituito dal QSO, anche per contatti già confermati, senza sovrascrivere uno State esistente. Questo può aiutare anche le statistiche basate sulle prefetture, come WAJA, quando LoTW restituisce il relativo campo.
- **Dettagli QSO:** la sezione della provenienza scorre e gestisce meglio le righe lunghe; lo State inferito più recente può essere confermato dalla sua voce di provenienza.
- **Orario dei QSO manuali:** la data e l'ora UTC di inizio si aggiornano quando comincia un inserimento manuale dopo un periodo di inattività. Una modifica manuale di data o ora viene rispettata; l'inserimento storico resta separato.
- **Informazioni sul nominativo:** durante l'inserimento vengono mostrate le indicazioni disponibili per LoTW ed eQSL e la disponibilità dei profili QRZ/HamQTH. Le etichette attenuate indicano informazioni non disponibili, non l'assenza dal servizio. Lo stato CRX e HRDLog non viene dedotto.
- **Cluster:** l'invio degli spot accetta nominativi speciali più lunghi, mantenendo i controlli esistenti sui messaggi decodificati. È stato inoltre protetto un caso limite nelle ricerche di nominativi composti solo da barre.

I risultati dei diplomi sono statistiche locali, non credito ufficiale. I dati dei country file e dei callbook sono suggerimenti: verificare posizione, zone e prove di conferma. CTY.DAT è una fonte aggiuntiva facoltativa da installare separatamente.
