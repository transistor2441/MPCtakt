# MPCtakt : manuel d'utilisation

[English](MANUAL.md) · **Français** · [Retour au README](../README.fr.md)

Version 0.58. MPCtakt est **en développement** : les pages et les réglages peuvent encore changer. Testé sur une MPC
Live III uniquement.

- [Comment marchent les contrôles](#comment-marchent-les-contrôles)
- [Les réglages faciles à confondre](#les-réglages-faciles-à-confondre)
- [PAD : EDIT, WAVE, AMP ENV, STRETCH](#pad)
- [FX : FILTER, EQ, FX, LFO](#fx)
- [BROWSE : KITS, GEN, SIMILAR, BROWSE](#browse)
- [MIX : MIXER, MASTER FX, MUTE, SIDECHAIN](#mix)
- [ROUTE : OUT, CHOKE, MONO, SAMPLE, DUCK](#route)
- [SETUP : MIDI, MAIN, COLOR](#setup)
- [Les banques de pads](#les-banques-de-pads)
- [MIDI](#midi)
- [MPCtakt Out](#mpctakt-out)
- [Limites connues](#limites-connues)

## Comment marchent les contrôles

- **Touches de fonction.** Les six touches sous l'écran ouvrent PAD, FX, BROWSE, MIX, ROUTE et SETUP. Appuie de nouveau
  sur la même touche pour passer à la page suivante.
- **Cur Pad** est le pad que règlent les pages PAD et FX. Il suit normalement le dernier pad frappé.
- **Rotatif :** tourne-le au doigt, avec son Q-Link, ou à la molette après l'avoir touché. Un double tap sur un rotatif à
  liste ouvre son menu.
- **Bouton poussoir** (LOAD, SAVE KIT, GENERATE…) : agit une fois par appui, rouge tant que le doigt est posé.
- **Interrupteur** (REVERSE, MODE, SYNC…) : chaque appui passe à l'autre valeur. Le texte du bouton donne l'état actuel.
- Les lignes de rotatifs sont les banques de Q-Links 1, 2, 3 dans l'ordre. Toucher un rotatif ou un interrupteur allume
  sa banque (les faders du MIXER aussi). Chaque Q-Link porte le nom du contrôle qu'il tourne ; sur une liste ou un
  interrupteur, il se comporte comme un rotatif ordinaire : chacune des N valeurs occupe 1/N de la course, un
  interrupteur change à mi-course, et la valeur ne fait jamais d'aller-retour. Les boutons poussoirs n'ont pas de Q-Link, sauf sur GEN (les Q-Links y choisissent les
  types de sons).
- En mode Program, les Q-Links règlent Cur Pad : Level, Pan, Pitch, Gain / Cutoff, Reso, Drive, F Type / Attack, Decay,
  Sus Level, Release / Start, End, Dly Send, Rev Send.

Le son d'un pad traverse : Sample → SRR / Bits → Filtre et Drive → EQ → niveau et pan des LFO → Fader, Mute, Solo, Pan →
Duck → Out. Les envois sont pris après le fader.

## Les réglages faciles à confondre

| Ces réglages | Différence |
|---|---|
| **Level** / **Gain** | Gain (-24 à +24 dB) passe en premier et corrige un sample trop faible ou trop fort. Il attaque aussi plus fort les effets. Level est le fader du pad. |
| **Start, End** / **Start Pos, End Pos** | Les deux mêmes points. Start Pos et End Pos (WAVE) se déplacent dans la partie visible de l'image : en zoomant, les pas sont plus fins. |
| **Sus Level** / **Sus Time** | Le niveau du palier / sa durée avant que le relâchement parte tout seul. |
| **Send 1 à 4** / **Dly, Rev, Cho Send** | Dly, Rev et Cho alimentent les effets de MPCtakt. Send 1 à 4 vont vers une piste MPCtakt Out, pour utiliser les effets de la MPC. |
| **Out** / **Send** | Out déplace tout le pad vers une autre piste. Un envoi en ajoute une copie. |
| **NEW KIT** / **GENERATE** / **SIMILAR** / **RANDOM** | Nouveaux types et nouveaux sons / nouveaux sons des mêmes types / un son proche pris dans ta bibliothèque / un son quelconque de ce type pris dans ta bibliothèque. |
| **SAVE KIT** / **SAVE AS** | Écrit par-dessus l'emplacement actuel / écrit dans le prochain emplacement libre, avec le nom tapé. |
| **Load Kit** / **Auto Load** | Ouvre la banque dans le navigateur / charge un kit dès que tu arrêtes de tourner Kit Prog. |
| **CC Rx** / **PC Rx** | Écouter les Control Change (réglages) / les Program Change (kits). |
| **Follow** / **Hold (s)** / **Pad Rule** | Quelles notes peuvent changer Cur Pad / combien de temps il reste en place après ton choix / comment juger une frappe douteuse pendant la lecture. |
| **Sync** (MAIN) / **LFO Sync**, **Tempo Sync**, **TS Sync** | Celui de MAIN concerne le rafraîchissement de l'écran, pas le tempo : laisse-le sur Automate. Les autres suivent le tempo. |

## PAD

### EDIT

| Réglage | Ce qu'il fait |
|---|---|
| **Cur Pad** | Choisit le pad à régler. |
| **Color** (à droite de Cur Pad) | Couleur du pad à l'écran : Auto (selon le type de son) ou une des 12 couleurs. |
| **Sample** | Choisit un fichier du dossier de samples. |
| **Level** | Volume du pad. 0.80 par défaut. |
| **Pitch** | -24 à +24 demi-tons. Le sample est lu plus vite ou plus lentement. |
| **Start**, **End** | La partie du sample qui est jouée. |
| **Reverse** | Lit le sample à l'envers. |
| **Mode** | **One Shot** joue jusqu'au bout du sample ou de l'enveloppe. **Gate** s'arrête quand tu relâches le pad. |
| **Out** | Main (cette piste) ou Bus 1 à 16 (une piste MPCtakt Out). |
| **Pan** | Gauche / droite. |
| **Mute**, **Solo** | Coupe le pad / ne joue que les pads en solo. |
| **Gain** | -24 à +24 dB, avant tout le reste. |
| **Mono** | Additionne la gauche et la droite d'un sample stéréo. |
| **Choke** | Groupe 1 à 8 : une frappe sur un pad du groupe coupe les autres (charleston ouverte et fermée). |
| **Duck** | Off, A, B ou A+B : le pad baisse quand ce sidechain se déclenche. |

### WAVE

Le sample sur un axe de temps : en rouge la partie jouée, en ambre l'enveloppe de volume, en vert la tête de lecture. Les temps sont écrits en bas de l'image (depuis Start), de même sur AMP ENV (temps de l'enveloppe).

| Réglage | Ce qu'il fait |
|---|---|
| **Poignées S et E** (sous l'image) | Glisse-les pour déplacer Start et End. |
| **Bande au-dessus de l'image** | Pose le doigt sur le point à garder ; glisse à droite pour zoomer, à gauche pour dézoomer. |
| **Bande à droite** | Glisse vers le haut pour agrandir la forme d'onde en hauteur. |
| **Glisser sur l'image** | Déplace la vue. |
| **ZOOM OFF** (en haut à droite) | Montre de nouveau tout le son, pour Cur Pad. Aussi sur AMP ENV et STRETCH. |
| **Start Pos**, **End Pos** | Start et End dans la partie visible. |
| **Pitch, Gain, Level, Mode, Reverse, Cur Pad** | Comme sur EDIT. |

**Chaque pad a son propre zoom.** Changer de pad n'emporte pas le zoom : un autre pad s'ouvre sur tout son son, et un pad
déjà zoomé se retrouve comme tu l'avais laissé. WAVE et STRETCH partagent la même vue ; AMP ENV a la sienne. ZOOM OFF
remet les deux à zéro. Un projet garde seulement le zoom du pad affiché au moment de la sauvegarde.

### AMP ENV

| Réglage | Plage | Ce qu'il fait |
|---|---|---|
| **Attack** | 0 à 2 s | Temps de montée. |
| **Decay** | 0 à 5 s | Descente vers Sus Level. |
| **Sus Level** | 0 à 1 | Niveau du palier. |
| **Sus Time** | 0 à 10 s, Inf | Durée du palier. Sur **Inf**, Gate attend que tu relâches le pad et One Shot joue le sample jusqu'au bout. |
| **Release** | 0 à 5 s | Extinction à la fin. |
| **A / D / R Curve** | -100 à +100 | 0 : ligne droite. Au-dessus : départ rapide. En dessous : départ lent. |
| **Poignées A, D, S, R** (sous l'image) | | Glisse-les pour régler les durées. |
| **Bandes à droite** | | Glisse vers le haut ou le bas : Sus Level et les trois courbes. |
| **ZOOM OFF** (en haut à droite) | | Montre de nouveau tout le son (voir [WAVE](#wave)). |

### STRETCH

Fait suivre à une boucle le tempo de la MPC sans changer sa hauteur.

| Réglage | Ce qu'il fait |
|---|---|
| **Stretch** | L'active. Vitesse = tempo de la MPC ÷ Orig BPM. |
| **Orig BPM** | Le tempo d'origine de la boucle, 40 à 240. |
| **BPM /2**, **BPM \*2** | Divise ou multiplie Orig BPM par deux. |
| **Guess BPM** | Lit le tempo dans le nom du fichier, ou le déduit de la longueur (1 à 16 mesures). |
| **TS Loop** | La partie jouée se répète jusqu'à l'arrêt du transport ou à la frappe suivante sur ce pad. |
| **TS Sync** | Allumé (**Bar**) : une frappe rejoint la boucle là où elle serait si elle avait démarré sur une mesure. Éteint (**Free**) : elle part du début. |
| **Grain** | 10 à 200 ms : petit pour les percussions, plus grand pour les sons tenus. |
| **ZOOM OFF** (en haut à droite) | Montre de nouveau tout le son (voir [WAVE](#wave)). |
| **Pitch**, **Cur Pad** | Comme sur EDIT. Pitch ne change plus la vitesse. |

## FX

### FILTER

La courbe est la vraie réponse du filtre. Derrière elle, deux spectres du pad : en gris (contour) avant SRR / BR et le filtre, en bleu après le filtre. Sur EQ, de même avant et après l'EQ.

| Réglage | Ce qu'il fait |
|---|---|
| **F Type** | Off, LP 12, LP 24, HP 12, HP 24, BP, Notch, Ladder, Comb +, Comb -, Vowel, Phaser. |
| **Cutoff** | 20 Hz à 20 kHz. Avec Vowel, passe par A E I O U. |
| **Reso** | Résonance. Avec Comb et Phaser : la réinjection ; avec Vowel : la netteté de la voyelle. |
| **Drive** | Saturation, même avec le filtre sur Off. |
| **Drv Pos** | **Post** (par défaut) sature le son filtré. **Pre** sature ce qui entre dans le filtre. |
| **Drv Type** | Soft, Tape, Tube, Fold (replie l'onde), Clip (dur). |
| **LEVEL**, **GAIN** (à droite) | Le Level et le Gain du pad. |

### EQ

Quatre bandes, une par colonne. Une bande à 0 dB ne coûte rien.

| Réglage | Ce qu'il fait |
|---|---|
| **EQ Type** | Off, Peak, Lo Shelf, Hi Shelf, HP, LP, BP, Notch. |
| **EQ Freq** | 20 Hz à 20 kHz. |
| **EQ Width** | Q de 0,1 (large) à 18 (étroit). |
| **EQ Gain** | -18 à +18 dB. Sans effet pour HP, LP, BP et Notch. |

### FX

| Réglage | Ce qu'il fait |
|---|---|
| **Dly Send**, **Rev Send**, **Cho Send** | Quantité envoyée au delay, à la reverb et au chorus de MPCtakt (réglés dans MIX > MASTER FX). |
| **Send 1 à 4** | Quantité envoyée vers une piste MPCtakt Out dont le Bus est Send 1 à 4. |
| **SRR** | Réduction d'échantillonnage : garde un échantillon sur N (1 = rien, jusqu'à 64). |
| **Bits** | Résolution, de 16 (propre) à 1. |

### LFO

Trois LFO par pad. **LFO 1 / LFO 2 / LFO 3** en haut choisissent celui qui est affiché. Sur les autres pages, un point
autour d'un rotatif montre qu'un LFO le fait bouger.

| Réglage | Ce qu'il fait |
|---|---|
| **Dest** | Ce qui bouge : Pitch, Level, Pan, Cutoff, Reso, Drive, Start, le gain et la fréquence des bandes d'EQ, SRR, Bits, les envois, et sur le FX LFO Pad seulement (réglé dans MASTER FX) Dly Time, Dly Fdbk, Rev Size et Cho Depth : sur les autres pads ces destinations ne sont pas proposées. **Nxt Speed** et **Nxt Depth** font bouger le LFO suivant (1 → 2 → 3 → 1). |
| **Depth** | Quantité, -64 à 63. Une valeur négative retourne l'onde. |
| **Wave** | Tri, Sine, Square, Saw, Exp, Ramp, Random. |
| **Sync** | Allumé : Speed est une valeur de note, au tempo. Éteint (Free) : une fréquence en Hz. |
| **Speed** | 0 arrête le LFO ; une valeur négative le fait tourner à l'envers. |
| **Mult** | Multiplie Speed, x1/8 à x256. |
| **Mode** | **Free** tourne sans arrêt. **Trig** repart à chaque frappe. **Hold** garde la valeur du moment de la frappe. **One** joue un cycle, **Half** un demi-cycle. |
| **Phase** | Point de départ de l'onde. |
| **Fade** | Négatif : la modulation arrive peu à peu après chaque frappe. Positif : elle s'en va. |
| **Polarity** | **Bipolar** : autour du réglage. **Up** : seulement au-dessus. **Down** : seulement en dessous. |
| **Offset** | Déplace le centre, -100 à +100 %. Avec Depth à 0, c'est un décalage fixe. |

## BROWSE

### KITS

Un kit contient les 16 pads avec leurs samples et leurs réglages, plus les effets communs et les sidechains.

| Réglage | Ce qu'il fait |
|---|---|
| **Kit Bank**, **Kit Prog** | Banque 0 à 127 et emplacement 1 à 128. `-` : emplacement vide. |
| **LOAD KIT** | Ouvre la banque dans le navigateur : touche un kit pour l'entendre, LOAD pour l'utiliser. |
| **SAVE KIT** | Enregistre dans l'emplacement actuel, **par-dessus le kit qui s'y trouve** (l'ancien fichier est gardé en `.bak`). |
| **SAVE AS** | Enregistre un nouveau kit, avec le nom tapé, dans le prochain emplacement libre. Jamais par-dessus un kit. |
| **AUTO LOAD** | Un kit se charge 0,4 s après que tu as arrêté de tourner. **Un emplacement vide vide les pads.** |
| **KIT FX** | Allumé : un kit apporte aussi ses réglages de delay, reverb, chorus et sidechains. Éteint : les tiens restent. |
| **PC Rx** | Load Kit : un Program Change charge un kit. Off : ignoré. |
| **Kit State** | Affichage : Loaded, Saved, Empty, Bad file, Missing smp (un sample est introuvable), No folder, Write err. |
| **RENAME KIT**, **RENAME BANK** | Donnent le nom tapé au kit ou au dossier de la banque. |
| **Clavier** | Tape le nom. DEL efface, CLR vide, `<` `>` déplacent le curseur, Aa change la casse. |

#### Changer de kit depuis la séquence

Les kits et les banques peuvent changer tout seuls pendant la lecture : un kit pour le couplet, un autre pour le drop. Il y
a deux façons :

| | Automation | Program Change |
|---|---|---|
| **Où** | Sur la piste de MPCtakt | Dans une piste MIDI envoyée vers MPCtakt |
| **Quoi enregistrer** | **Kit Bank** et **Kit Prog** | Bank Select, puis Program Change |
| **Ce qui doit être activé** | **AUTO LOAD** | **PC Rx** sur Load Kit, et **Bank CC** (SETUP > MIDI) sur le CC utilisé |
| **Numérotation** | Kit Prog 1 = kit 1 | Program Change 0 = kit 1 |
| **Quand il se charge** | 0,4 s après le dernier mouvement | dès l'arrivée du message |

- Pour un changement sur le temps, préfère le Program Change. Dans les deux cas, les samples sont lus avant la bascule :
  place donc le changement un peu en avance.
- Les notes déjà lancées finissent avec leur ancien son.
- Ne passe pas par un emplacement vide : il vide les pads.
- Éteins **KIT FX** pour garder les mêmes delay, reverb, chorus et sidechains d'un kit à l'autre.
- Enregistre d'abord tes kits : un changement de kit remplace les réglages non sauvegardés.

### GEN

Fabrique des sons par synthèse. Les fichiers vont dans `Samples/Gen`.

| Réglage | Ce qu'il fait |
|---|---|
| **Gen 01 à 16** | Le type de son de chaque pad. |
| **CHANGE / KEEP** | KEEP protège le pad des quatre boutons ci-dessous. |
| **Gen Style** | Caractère des sons, et types que NEW KIT donne aux pads. |
| **Gen Key** | Tonalité des sons accordés. Auto : NEW KIT en tire une. |
| **NEW KIT** | Donne aux pads en CHANGE les types du style, puis fabrique leurs sons. |
| **GENERATE** | Fabrique de nouveaux sons pour les pads en CHANGE, avec les mêmes types. |
| **SIMILAR** | Leur donne le prochain son proche de ta bibliothèque. |
| **RANDOM** | Leur donne un son de leur type, tiré au hasard dans ta bibliothèque. |
| **Gen Scope** | **Sample Only** : le filtre, les effets, les LFO et le niveau du pad restent. **Sample + Settings** : ils reviennent d'abord à leurs valeurs par défaut. |

**Vocal** et **Break Loop** viennent de la bibliothèque ; les autres types sont fabriqués. Appuie sur SAVE KIT pour garder
le résultat.

### SIMILAR

Trouve des sons proches de celui de Cur Pad, dans des dossiers que tu choisis. Rien n'est trouvé tant que la bibliothèque
ne contient pas au moins un dossier analysé.

| Réglage | Ce qu'il fait |
|---|---|
| **ADD** | Ajoute le dossier ouvert sur la page BROWSE, avec ses sous-dossiers. |
| **REMOVE** | Retire le dossier choisi de la bibliothèque (appuie deux fois). Tes fichiers ne sont pas effacés. |
| **ON / OFF** | Garde le dossier, mais ne cherche pas dedans. |
| **SCAN** | Relit tous les fichiers. Deux fois en moins de 3 s : analyse tout de nouveau. |
| **Analyse** | **When Stopped** : travaille seulement transport arrêté. **Always** : aussi pendant la lecture. |
| **Liste** | Touche pour entendre, touche encore pour charger. Bande **WHEEL** : touche-la et la molette fait défiler. |
| **< PREV**, **NEXT >** | Mettent directement le son précédent ou suivant sur le pad. |
| **LOAD** | Charge la ligne choisie. |
| **SET REF** | Le son actuel du pad devient la nouvelle référence de la recherche. |
| **UNDO** | Revient en arrière, jusqu'à 24 pas. |
| **VARY KIT** | Donne un son proche à chaque pad en CHANGE (page GEN). |
| **Vary Amt** | Écart pour VARY KIT et le SIMILAR de GEN : Close, Medium, Far. |
| **Same Type** | Seulement des sons du même type. |
| **Sim Type** | Ce type. Auto : le type trouvé pour le son. |
| **Per Folder** | Nombre maximum de sons d'un même dossier. |
| **Timbre, Tone, Shape, Pitch Wt, Length** | Poids de chaque critère : couleur, brillance et bruit, enveloppe, hauteur, durée. |
| **Sim Browse** | Fait défiler la liste. |

### BROWSE

| Réglage | Ce qu'il fait |
|---|---|
| **Liste** (à gauche) | Glisse pour défiler. Touche un dossier pour l'ouvrir, un fichier pour le choisir et l'entendre. |
| **Emplacements** (à droite) | Dossier de samples, kits, favoris (`*`), dossiers récents (`>`) et disques. |
| **Browse** | Une ligne par cran. Touche-le une fois et la molette le pilote ; pousse la molette pour ouvrir ou charger. |
| **UP** | Dossier parent. |
| **LOAD** | Met le fichier choisi sur Cur Pad. Un kit va dans l'emplacement actuel ; un kit de la MPC (`.xpm`) donne ses 16 premiers sons (voir [Les kits de la MPC](#les-kits-de-la-mpc)). |
| **PAD LOAD** | Allumé : choisis un fichier, puis frappe le pad qui doit le recevoir. Cette frappe charge au lieu de jouer. Reste allumé jusqu'à ce que tu l'éteignes. |
| **CLEAR** | Enlève le sample de Cur Pad. |
| **FAV** | Ajoute le dossier ouvert aux favoris, ou l'en retire (4 au plus). |
| **AUTO PREV** | Joue un fichier quand tu le choisis. |
| **Prev Level** | Volume de cette écoute. |

Fichiers lus : WAV, AIFF, FLAC, MP3, OGG. **Dossier de dépôt :** les fichiers copiés dans `Content/Drop` sont chargés tout
seuls, puis rangés dans `Content/Dropped`.

#### Les kits de la MPC

MPCtakt charge les kits de la MPC (programmes de batterie, `.xpm`), mais **uniquement leurs 16 premiers sons** : les pads A01
à A16. Les banques B à H sont ignorées. Choisis le `.xpm` sur la page BROWSE et appuie sur LOAD : il remplace les 16 pads.
Utilise ensuite SAVE AS (KITS) pour le garder comme kit MPCtakt.

| Repris du kit de la MPC | Pas repris |
|---|---|
| Sample (la première couche de chaque pad seulement), accordage, volume (va dans Gain), panoramique, début et fin, lecture inversée, One Shot ou Gate, mono, groupe de mute (devient Choke) | Les pads B01 et suivants, les autres couches, les enveloppes, les filtres, les LFO, les effets |

- Les samples doivent être à côté du `.xpm` ou dans son dossier `_[ProgramData]`, comme la MPC les enregistre. **Kit State**
  affiche *Missing smp* s'il en manque un.
- Les kits plus anciens (format MPC 2) donnent moins de réglages : sample, accordage, panoramique, One Shot ou Gate, groupe de
  mute.

## MIX

### MIXER

Une tranche par pad : numéro et nom, mètre, fader (Level), Pan, Gain, MUTE, SOLO, et la sortie en bas (double tap pour la
changer). Touche un fader et la molette le règle.

### MASTER FX

Les trois effets communs. **DELAY / REVERB / CHORUS**, à droite de l'image, choisissent celui qui est affiché. Les
rotatifs et leurs Q-Links prennent les noms des réglages de cet effet, rangés à gauche sans trou. Un emplacement que
l'effet n'utilise pas n'a pas de nom et son Q-Link ne fait rien.

**FX LFO Pad** (sur les trois effets) : les effets communs n'appartiennent à aucun pad. Ce réglage choisit le seul pad
dont les LFO peuvent bouger Dly Time, Dly Fdbk, Rev Size et Cho Depth.

| Delay | Ce qu'il fait |
|---|---|
| **Tempo Sync** | Allumé : Dly Time est une valeur de note. Éteint : 10 à 2000 ms. |
| **Dly Time** | Temps entre les échos. |
| **Dly Fdbk** | Nombre d'échos, 0 à 95 %. |
| **Dly Width** | Largeur stéréo. |
| **Ping Pong** | Les échos passent de gauche à droite. |
| **Dly HP**, **Dly LP** | Coupent les graves et les aigus des échos. |
| **Dly Level** | Volume de l'effet. |
| **Dly>Rev** | Part des échos envoyée dans la reverb. |
| **Dly Out** | Main ou un bus. |
| **Dly Pre** | Attente avant le premier écho : 0 à 500 ms, ou une valeur de note avec Tempo Sync. Les échos suivants restent espacés de Dly Time. |

| Reverb | Ce qu'il fait |
|---|---|
| **Rev Type** | Room, Hall, Plate, Spring, Shimmer (la queue monte d'une octave). |
| **Rev Size** | Longueur de la queue. |
| **Rev Pre** | Délai avant le début de la reverb. |
| **Tempo Sync** | Allumé : Rev Pre et Rev Size deviennent des valeurs de note et des mesures. |
| **Rev Damp** | Au-dessus de cette fréquence, la queue s'assombrit. |
| **Rev HP**, **Rev LP** | Coupent les graves et les aigus. |
| **Rev Level**, **Rev Out** | Volume et sortie. |
| **Freeze** | Allumé : la queue tient sans s'éteindre et plus aucun son n'y entre. Éteint : elle décroît normalement. |

| Chorus | Ce qu'il fait |
|---|---|
| **Cho Depth**, **Cho Speed** | Ampleur et vitesse du mouvement. |
| **Tempo Sync** | Allumé : Cho Speed est une durée de cycle en valeur de note (8 bars à 1/64). |
| **Cho Width** | Largeur stéréo (décalage de la voix de droite). |
| **Cho HP**, **Cho LP** | Coupent les graves et les aigus du chorus. |
| **Cho Mode** | Chorus, Flanger (délai très court avec réinjection, l'effet « avion ») ou Phaser (filtres déphaseurs balayés). |
| **Rich** | Chorus : une deuxième paire de voix. Flanger : plus de réinjection. Phaser : 8 étages au lieu de 4. |
| **Cho Level**, **Cho>Rev**, **Cho Out** | Volume, part envoyée dans la reverb, sortie. |

Si tu n'entends rien, monte d'abord l'envoi du pad dans FX > FX.

### MUTE

MUTE et SOLO des 16 pads. Voir aussi les [banques de pads](#les-banques-de-pads) C, E et G.

### SIDECHAIN

Deux sidechains. **SC A / SC B**, à droite de l'image, choisissent celui qui est affiché. Pour faire baisser un pad avec le kick : mets
**SC Pad** sur le pad du kick, puis **Duck** sur A pour le pad qui doit baisser.

| Réglage | Ce qu'il fait |
|---|---|
| **SC Pad** | Le pad qui lance la courbe. Off : jamais. |
| **SC Curve** | Forme de la remontée : Linear, Exp, Log, S-Curve, Sine, Gate. |
| **SC Tension** | Déforme la remontée : plus tôt en dessous de 0, plus tard au-dessus. |
| **SC Attack** | Temps de descente, 0 à 200 ms. |
| **SC Hold** | Temps passé en bas. |
| **SC Len Mode**, **SC Length** | Longueur en ms, ou en valeur de note : le même rotatif, selon SC Len Mode. |
| **SC Depth** | Profondeur de la baisse. |
| **SC Vel Sens** | 0 : toujours la même baisse. 100 : une frappe forte baisse davantage. |
| **SC Trig Mode** | One Shot : la longueur décide. Held : reste en bas tant que le pad est tenu. |
| **SC Duck FX** | Fait baisser aussi les retours des effets communs. |
| **SC CC Out** | Envoie aussi la courbe en CC MIDI sur le port « MPCtakt Midi Out », pour le MIDI Learn. |
| **SC Out Ch**, **SC Out CC** | Canal et numéro de ce CC. |
| **SC Min**, **SC Max** | Valeur du CC en bas et au repos. Ils ne changent pas la baisse à l'intérieur de MPCtakt. |

## ROUTE

Un réglage pour les 16 pads, disposés comme les pads.

| Page | Ce qu'elle règle |
|---|---|
| **OUT** | Main ou Bus 1 à 16. |
| **CHOKE** | Groupe d'étouffement. |
| **MONO** | Stereo ou Mono. |
| **SAMPLE** | Le fichier. |
| **DUCK** | Off, A, B ou A+B. |

## SETUP

### MIDI

| Réglage | Ce qu'il fait |
|---|---|
| **CC Rx** | Les Control Change bougent les réglages. |
| **CC Target** | **Channel** : le canal MIDI N règle le pad N. **Cur Pad** : tous les canaux règlent le pad en cours. |
| **CC Map** | Table fixe : numéros de MPCtakt ou du Digitakt II. Les deux sont affichés sur la page. |
| **MIDI Learn** | Appuie, bouge un réglage, puis envoie un CC (ou le CC d'abord). |
| **Clear Learn** | Oublie tous les CC appris. |
| **Bank CC** | Quel CC choisit la banque de kits avant un Program Change : CC0, CC32 ou les deux. |
| **MIDI Out** | Expérimental : envoie les réglages en CC sur « MPCtakt Midi Out » quand ils changent. |
| **OXI Colors** | Envoie les couleurs des pads à un OXI ONE équipé de [MPCoxiOne](https://github.com/transistor2441/MPCoxiOne). Une seule instance. |

### COLOR

La couleur de chaque pad à l'écran. Un plugin ne peut pas allumer les pads de la MPC.

### MAIN

| Réglage | Ce qu'il fait | Valeur habituelle |
|---|---|---|
| **Proto** | Rien. La MPC touche parfois au premier réglage d'un plugin ; celui-ci encaisse. | n'y touche pas |
| **Base Note** | Note du pad 1. Le pad N joue Base Note + N - 1. | 0 (C-2) |
| **Learn Base** | Le prochain pad frappé devient Base Note. | Off |
| **Master** | Volume de tout le plugin. | 0.80 |
| **Sync** | Comment le plugin demande à la MPC de rafraîchir l'écran. Sans rapport avec le tempo. | Automate |
| **Samples** | Affichage : nombre de samples trouvés. | |
| **Follow** | Quelles notes changent Cur Pad. **Pads** : tous les pads à l'arrêt, seulement ceux qui semblent joués à la main pendant la lecture. **Always** : toutes les notes, séquence comprise. **Stopped** : seulement à l'arrêt. **Locked** : seulement le rotatif Cur Pad. | Pads |
| **Hold (s)** | Après un choix avec Cur Pad ou un changement de réglage, les notes ne peuvent pas changer Cur Pad pendant ce nombre de secondes, en lecture. | 4 |
| **Align** | Auto : compense le petit retard des pistes MPCtakt Out. | Auto |
| **Bank Keys** | Les banques C, E et G agissent sur la page. Off : ignorées. | On |
| **Pad Rule** | Comment juger une frappe douteuse pendant la lecture. **Safe** attend le relâchement. **Fast** l'accepte tout de suite si la MPC ne donne pas la position. | Safe |
| **Redraw** | Comment forcer l'apparition des images à l'ouverture d'une page. | Flip 1 col |

## Les banques de pads

La banque A joue les 16 sons. Les banques C, E et G agissent sans son, selon la page affichée, même pendant la lecture :

| Page | Banque C | Banque E | Banque G |
|---|---|---|---|
| **GEN** | Keep / Change | nouveau son pour ce pad | son proche de la bibliothèque |
| **MUTE**, **MIXER** | mute | solo | muet tant qu'il est tenu |
| **KITS** | charge les kits 1 à 16 | 17 à 32 | 33 à 48 |
| **SIMILAR** | choisit ce pad | son proche suivant | précédent |
| **Autres pages** | choisit le pad sans le jouer | copie ses réglages | les colle (le sample reste) |

N'utilise pas les banques B, D, F et H : elles partagent des notes avec leurs voisines. Les notes d'une séquence sur les
banques C, E et G agissent aussi, ce qui permet des mutes programmés.

## MIDI

- **Kits :** avec PC Rx allumé, le Program Change N charge le kit N + 1 de la banque.
- **Ordre des CC de l'EQ :** type, fréquence, largeur, gain, pour chaque bande. **Des LFO :** speed, mult, fade, dest,
  wave, phase, mode, depth.
- Les CC 0 et 32 sont le Bank Select ; 120 à 127 sont ignorés. Un CC appris passe avant la table.
- Les réglages sans CC fixe (SRR, envois, stretch, effets communs…) sont accessibles par MIDI Learn.

## MPCtakt Out

Joue un bus de MPCtakt sur sa propre piste, avec ses effets, ses envois et son volume. Voir aussi le
[guide des sorties multiples](multiout.md) (en anglais).

| Réglage | Ce qu'il fait |
|---|---|
| **Bus** | Bus 1 à 16 (les pads envoyés là avec Out) ou Send 1 à 4. |
| **Level** | Volume. 0.80 : niveau inchangé. |
| **Mute** | Coupe cette sortie. |
| **Order** | Laisse sur Auto. After / Before forcent l'ordre des pistes si le son craque. |
| **Phase** | Affichage : à quel moment cette piste est traitée par rapport à MPCtakt. |
| **Link** | Affichage : OK, ou « No main » quand MPCtakt ne tourne pas. |
| **Resyncs** | Affichage : nombre de recalages. Il ne devrait presque plus bouger après le chargement. |

Mets le mute de la piste en mode **Audio** : elle ne reçoit pas de MIDI, donc un mute Event n'a aucun effet.

## Limites connues

- **La sélection d'un pad avec la banque A pendant la lecture n'est pas complètement opérationnelle.** La MPC ne dit pas à
  un plugin si une note vient d'un pad ou du séquenceur : MPCtakt doit donc deviner. Un pad frappé peut ne pas être
  sélectionné, ou une note de la séquence peut changer le pad affiché. Le son n'est pas touché. **Solutions fiables :** la
  banque C, qui choisit un pad sans le jouer ; le rotatif Cur Pad ; ou Follow sur *Stopped* ou *Locked*. Transport arrêté,
  la banque A sélectionne normalement.
- Kits de la MPC (`.xpm`) : seuls les 16 premiers sons sont chargés, une couche par pad (voir
  [Les kits de la MPC](#les-kits-de-la-mpc)).
- Un seul MPCtakt par projet.
- 4 voix par pad ; les fichiers de plus de 60 s sont coupés.
- La MPC garde Shift pour elle, et un plugin ne peut pas allumer ses pads.
- Après une mise à jour, un ancien projet peut garder ses anciennes affectations de Q-Links : retire le plugin et
  remets-le.
