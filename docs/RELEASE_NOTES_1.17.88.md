# DecoDXLog 1.17.88

## English

Changes since 1.17.86 include the accessibility work from 1.17.87 and the following updates:

- **Accessibility:** Setup → Theme & density → Accessibility offers interface sizes of 100%, 125% and 150%, high contrast and increased spacing. The size change requires a restart; the other options apply immediately. Keyboard focus, screen-reader labels for key icon controls and scrolling on smaller screens have also been improved. Existing appearance is retained by default.
- **FreeDV Reporter:** a new read-only panel can connect to the public station feed on request and show callsigns, grids, frequencies, modes, transmit/receive state and available reports. It does not publish station or transmission reports.
- **Translations:** all 15 language catalogues have been updated from the current source, including messages used by asynchronous callbacks. Existing completed translations were retained. Newly added translations are machine-generated and require linguistic review, especially for radio terminology and award rules. Traditional Chinese was generated from simplified Chinese with a local conversion.
- **Interface reliability:** corrected startup warnings involving the radio-net and VUCC save dialogs, the awards contact window, custom-field updates in New QSO, and conflict controls in the QSO details. Completed existing Italian translations and replaced deprecated Qt API usage.
- **Verification:** added automated checks for loading all 15 translation catalogues, placeholders and plural forms, and for the FreeDV Reporter connection and error handling.

The FreeDV public-feed integration was checked with a simulated local server and a read-only connection to the public feed; availability and behaviour of the external service can change. Machine-generated translations are not a substitute for review by native speakers. Platform installers are produced separately; check the release assets for availability.

## Italiano

Le modifiche dalla 1.17.86 comprendono il lavoro sull'accessibilità della 1.17.87 e i seguenti aggiornamenti:

- **Accessibilità:** in Impostazioni → Tema e densità → Accessibilità sono disponibili dimensioni dell'interfaccia al 100%, 125% e 150%, alto contrasto e spaziatura aumentata. Il cambio dimensione richiede il riavvio; le altre opzioni sono immediate. Migliorati anche il focus da tastiera, le etichette per i lettori di schermo sui principali comandi a icona e lo scorrimento sugli schermi più piccoli. L'aspetto precedente resta quello predefinito.
- **FreeDV Reporter:** un nuovo pannello di sola lettura può collegarsi su richiesta al feed pubblico e mostrare nominativi, locatori, frequenze, modi, stato di trasmissione/ricezione e rapporti disponibili. Non invia rapporti sulla stazione o sulle trasmissioni.
- **Traduzioni:** aggiornati dal codice corrente tutti i 15 cataloghi linguistici, inclusi messaggi usati nei callback asincroni. Le traduzioni già completate sono state conservate. Le nuove traduzioni sono automatiche e richiedono revisione linguistica, in particolare per la terminologia radio e le regole dei diplomi. Il cinese tradizionale è stato ottenuto dal cinese semplificato con una conversione locale.
- **Affidabilità dell'interfaccia:** corretti avvisi all'avvio relativi alle finestre di salvataggio radio net e VUCC, alla finestra dei contatti per i diplomi, all'aggiornamento dei campi personalizzati in Nuovo QSO e ai controlli dei conflitti nella scheda QSO. Completate traduzioni italiane già presenti e sostituiti utilizzi di API Qt deprecate.
- **Verifiche:** aggiunti controlli automatici per il caricamento dei 15 cataloghi, segnaposto e plurali, e per la connessione e la gestione degli errori di FreeDV Reporter.

L'integrazione con il feed pubblico FreeDV è stata verificata con un server locale simulato e con una connessione in sola lettura al feed pubblico; disponibilità e comportamento del servizio esterno possono cambiare. Le traduzioni automatiche non sostituiscono la revisione di persone madrelingua. I pacchetti vengono prodotti separatamente: verificare gli allegati disponibili nella release.
