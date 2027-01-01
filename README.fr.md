# MPCtakt

[English](README.md) · **Français**

![Tuile de MPCtakt](docs/images/tile.png) ![Tuile de MPCtakt Out](docs/images/tile-out.png)

Un sampler de batterie à 16 pads pour MPC autonome, avec des effets par pad, un générateur de sons et des sorties
multiples.

![La page EDIT](docs/images/edit.png)

> **En développement, bêta 0.57.2.** Testé sur une **MPC Live III** uniquement. Il évolue vite : sauvegarde souvent tes
> projets, et garde une copie avant de mettre à jour.

**[Télécharger la dernière version](https://github.com/transistor2441/MPCtakt/raw/main/download/mpctakt-0.57.2-mpc.zip)** · **[Manuel d'utilisation](docs/MANUAL.fr.md)** ·
[Historique](CHANGELOG.md) (en anglais)

## Ce qu'il fait

- **16 pads**, 4 voix chacun : vélocité, groupes de choke, One Shot / Gate, début et fin, lecture inversée, hauteur,
  enveloppe avec courbes, et time-stretch qui peut suivre le tempo.
- **Des effets sur chaque pad** : filtre (11 types) avec drive, EQ 4 bandes, réduction d'échantillonnage et de
  résolution, 3 LFO.
- **Des effets communs** : delay, reverb (Room, Hall, Plate, Spring, Shimmer) et chorus.
- **Sidechain A / B** : un pad fait baisser d'autres pads et les retours d'effets, et peut envoyer sa courbe en CC MIDI.
- **GEN** : fabrique des sons de batterie et des kits entiers par synthèse, dans 10 styles, sans aucun sample.
- **SIMILAR** : trouve dans ta bibliothèque des sons proches de celui d'un pad.
- **Navigateur et kits** : préécoute, favoris, WAV / AIFF / FLAC / MP3 / OGG, 128 banques de kits.
- **Charge les kits de la MPC** (programmes de batterie, `.xpm`), mais **uniquement leurs 16 premiers sons** (pads A01 à
  A16) ([ce qui est repris](docs/MANUAL.fr.md#les-kits-de-la-mpc)).
- **Changements de kit dans la séquence** : automatise le kit et la banque, ou envoie Bank Select et Program Change, pour
  passer d'un kit à l'autre pendant la lecture ([comment faire](docs/MANUAL.fr.md#changer-de-kit-depuis-la-séquence)).
- **MIDI** : une table de CC inspirée du Digitakt II (un canal par pad) et le MIDI Learn.
- **Sorties multiples** : chaque pad peut partir vers un des 16 bus, joués sur d'autres pistes par le plugin compagnon
  **MPCtakt Out**.

| GEN : générer un kit | MIXER |
|---|---|
| ![La page GEN](docs/images/gen.png) | ![La page MIXER](docs/images/mixer.png) |

*Images dessinées par l'outil d'aperçu du SDK, pas des photos de la MPC.*

## Installer

Il faut **MPC OS 3.10.1** ou plus récent.

1. Télécharge [`mpctakt-0.57.2-mpc.zip`](https://github.com/transistor2441/MPCtakt/raw/main/download/mpctakt-0.57.2-mpc.zip) et décompresse-le.
2. Copie les deux dossiers `transistor2441 - VST - MPCtakt` et `transistor2441 - VST - MPCtakt Out` dans un dossier nommé
   `VST2 Plugins`, à la racine d'un disque de la MPC (interne, SSD, carte SD ou USB).
3. Sur la MPC, dans **Preferences > Enhancements (Beta)**, active **Enable Enhancements** et **External Plugin Support**.
4. Redémarre la MPC. MPCtakt est dans **External Plugins**.

**Mettre à jour :** copie les nouveaux dossiers par-dessus les anciens. Tes kits restent en place, mais sauvegarde d'abord
`Content/Kits`.

### Quelles MPC ?

| Génération | Modèles | État |
|---|---|---|
| Gen 2 (64 bits) | MPC Live III | Testé |
| Gen 2 (64 bits) | Autres MPC 64 bits | Même version, non essayée |
| Gen 1 (32 bits) | Live, Live II, One, X, Key 61, Force… | Compilée et fournie, **non essayée sur une machine** |

Si tu l'essaies sur un autre modèle, [ouvre une issue](https://github.com/transistor2441/MPCtakt/issues) avec le modèle, la
version de MPC OS et ce qui s'est passé, même si tout marche.

## Premiers pas

1. Charge MPCtakt sur une piste plugin. Dans Pad Perform, choisis *Chromatic*, *C*, octave la plus basse, banque A : les 16
   pads jouent les 16 sons. Sinon, utilise **Learn Base** (SETUP > MAIN) et frappe le pad 1.
2. **BROWSE** charge tes samples ; **GEN** > *New Kit* fabrique un kit à partir de rien.
3. Les pages suivent **Cur Pad**, le dernier pad joué, et les Q-Links suivent la page.
4. Enregistre le résultat dans **BROWSE > KITS**.

**Chaque réglage est décrit dans le [manuel d'utilisation](docs/MANUAL.fr.md).**

## Limites connues

- **La sélection d'un pad avec la banque A pendant la lecture n'est pas complètement opérationnelle.** La MPC ne dit pas à
  un plugin si une note vient d'un pad ou du séquenceur : le pad affiché peut donc être faux. Le son n'est pas touché.
  Utilise plutôt la banque C (elle choisit sans jouer) ou le rotatif Cur Pad ; voir le
  [manuel](docs/MANUAL.fr.md#limites-connues).
- Kits de la MPC (`.xpm`) : seuls les 16 premiers sons (pads A01 à A16) sont chargés, un sample par pad.
- 4 voix par pad (une 5e frappe éteint la plus ancienne en 2 ms) ; les fichiers de plus de 60 s sont coupés ; les samples
  restent en mémoire.
- La MPC ne transmet pas Shift aux plugins.
- Un écrêteur doux garde la sortie sous 0 dBFS : c'est une sécurité, pas un limiteur.
- Un seul MPCtakt par projet : plusieurs partageraient les mêmes bus.

Ce qui attend encore une vérification sur la machine est dans [docs/WISHLIST.md](docs/WISHLIST.md).

## Retours et aide

Rapports de bugs, retours d'utilisation, conseils et contributions sont les bienvenus dans les
[issues](https://github.com/transistor2441/MPCtakt/issues). Après un plantage ou un gel, joins `Content/blackbox.txt` si le
fichier existe.

La compilation et les tests sont décrits dans le [README en anglais](README.md#build-and-test).

## Licence

MIT, voir [LICENSE](LICENSE). Les décodeurs et `stb_image.h` dans `src/third_party/` gardent leurs propres licences
(domaine public, MIT-0 ou MIT).
