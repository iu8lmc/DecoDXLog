# DecoDXLog 1.17.86

## English

Changes since 1.17.85:

- **Settings transfer:** export portable preferences, station profiles and supported resources to JSON; review an import before applying it on restart. Device-specific settings are optional and require review. Existing conflicting profiles and resources are preserved.
- **Credentials:** optional separate protected export and import for supported service credentials and cluster login commands. The Cloud session is not transferred; sign in again on the destination. QSL automatic uploads are paused during credential import.
- **Awards:** VUCC and CQ DX Marathon have separate windows. Marathon has year, station, band and mode filters and review/export tools. These are local previews, not official award credit or submission. DXCC lists can be sorted by name or prefix, with clickable band/callsign cells to review contacts.
- **LoTW:** export a text report of the latest download and contact detail changes.
- **Callsign lists:** imported offline lists can be linked to a local source file for later updates; shared snapshots are retained while still in use.
- **Interface and transfer reliability:** improvements to settings previews, conflict reporting, safe startup after importing radio settings, and handling of existing or incomplete local configuration. Club Log legacy key restoration and Wavelog station selection handling have also been improved.

Settings transfer does not replace a log backup and does not include QSO records. Some settings and resources remain outside its scope; a conflicting callsign list ID retains the destination list. Review device paths and re-enable connections deliberately. The platform packages are built separately; check the release assets for availability.

## Italiano

Modifiche rispetto alla 1.17.85:

- **Trasferimento impostazioni:** esportazione in JSON delle preferenze portabili, dei profili di stazione e delle risorse supportate; anteprima dell'importazione e applicazione al riavvio. I dati dei dispositivi sono facoltativi e richiedono verifica. Profili e risorse locali in conflitto vengono conservati.
- **Credenziali:** esportazione e importazione facoltativa in un file protetto separato per i servizi supportati e i comandi di accesso cluster. La sessione Cloud non viene trasferita: occorre accedere nuovamente sul computer di destinazione. Gli invii automatici QSL sono sospesi durante l'importazione delle credenziali.
- **Diplomi:** VUCC e CQ DX Marathon hanno finestre separate. La Marathon offre filtri per anno, stazione, banda e modo e strumenti di revisione ed esportazione. Sono anteprime locali, non crediti ufficiali o invii del diploma. Gli elenchi DXCC possono essere ordinati per nome o prefisso; le celle banda/nominativo consentono di consultare i contatti.
- **LoTW:** esportazione in testo del rapporto dell'ultimo download e delle modifiche ai dettagli dei QSO.
- **Liste nominativi:** le liste offline importate possono essere collegate a un file locale per gli aggiornamenti successivi; le copie condivise vengono conservate finché sono utilizzate.
- **Interfaccia e affidabilità del trasferimento:** migliorate l'anteprima, la segnalazione dei conflitti, l'avvio dopo l'importazione di profili radio e la gestione delle configurazioni locali incomplete. Migliorata anche la gestione della chiave Club Log precedente e della stazione Wavelog ripristinata.

Il trasferimento delle impostazioni non sostituisce un backup del log e non contiene i QSO. Alcune impostazioni e risorse non sono incluse; in caso di identificativo di lista nominativi in conflitto viene mantenuta la lista presente sul computer di destinazione. Controllare porte e percorsi dei dispositivi prima di riattivare le connessioni. I pacchetti vengono generati separatamente: verificare gli allegati disponibili nella release.
