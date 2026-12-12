# TP - Communications IoT - Protocole LoRaMesh sur SX127x

- Lucas Givaldo Dos Santos Torres
- Dhomini Bezerra Picanço

---


## Configuration du préambule LoRa

Dans la section « Commandes supplémentaires » du [chapitre 6 du tutoriel RIOT-wyres](https://github.com/CampusIoT/RIOT-wyres/blob/main/tutoriel/06.md), il est proposé d'ajouter une commande permettant de configurer la longueur du préambule LoRa à l'aide de l'option `NETOPT_PREAMBLE_LENGTH`.

Dans notre implémentation, nous avons choisi de fixer la longueur du préambule à **16 symboles**, plutôt que d'ajouter une commande dédiée. Cette configuration est directement intégrée à la fonction `lora_setup_cmd()`.

La longueur du préambule est définie de la manière suivante:

```c
/* Preamble length in symbols */
uint16_t lora_preamble = 16U;
```

Cette valeur est ensuite transmise au pilote du transceiver SX127x à travers l'interface `netdev` de RIOT:

```c
netdev->driver->set(netdev, NETOPT_PREAMBLE_LENGTH,
                    &lora_preamble, sizeof(lora_preamble));
```

Ainsi, à chaque exécution de la commande `setup`, la longueur du préambule est configurée en même temps que les autres paramètres de modulation LoRa: la bande passante (BW), le facteur d'étalement (SF) et le taux de codage (CR).

Par exemple:

```bash
setup 125 7 5
```

Cette commande configure les paramètres suivants:

| Paramètre | Valeur |
|---|---|
| Bande passante (BW) | 125 kHz |
| Facteur d'étalement (SF) | 7 |
| Taux de codage (CR) | 4/5 |
| Longueur du préambule | 16 symboles |

Le préambule permet au récepteur de détecter le début d'une transmission et de se synchroniser avec le signal reçu.Le préambule appartient à la couche physique (PHY) LoRa et est automatiquement généré par le transceiver. Il ne fait donc pas partie de la structure des trames de notre protocole LoRaMesh et ne nécessite aucune modification des fonctions d'encodage ou de décodage de ces trames.

---

## Protocole LoRaMesh

### Interface et format des trames

`protocol.h` déclare les fonctions du protocole et définit la structure `p_message`. Une trame contient un en-tête de 10 octets, une charge utile de 0 à 30 octets et un CRC de 2 octets.

L’en-tête contient les identifiants de l’émetteur et du destinataire, le type de message, le nombre de sauts restants, cinq identifiants de relais et la longueur de la charge utile. La valeur `0` indique une case libre dans `repID`.

### Fonctions de `protocol.c`

| Fonction | Rôle |
| --- | --- |
| `id_set()` | Définit l’identifiant local utilisé pour l’émission et le relais. |
| `code_mess()` | Sérialise le message dans un tampon et ajoute un CRC-16/CCITT-FALSE calculé sur l’en-tête et la charge utile. Le byte de poids fort du CRC est transmis en premier. La fonction renvoie la taille totale de la trame ou une erreur. |
| `decode_mess()` | Vérifie la taille de la trame et son CRC avant de remplir la structure `p_message`. Renvoie `-EBADMSG` si le CRC est incorrect. |
| `send_message()` | Encode la trame et la transmet au pilote radio. Cette fonction interne est utilisée pour l’émission et le relais. |
| `sender()` | Prépare un message texte (type `0x10`) avec l’identifiant local, le destinataire, cinq sauts restants et un tableau de relais vide, puis transmet la trame. |
| `repeater()` | Vérifie que le nœud local est distinct de l’émetteur et du destinataire et qu’il ne figure pas déjà dans `repID`. Si le compteur est compris entre 1 et 5 et que la case d’indice `5 - remainingHop` est libre, la fonction y inscrit l’identifiant local sur une copie du message, décrémente le compteur, puis renvoie la trame avec un CRC recalculé. |

### Intégration dans `main.c`

- `sender <id_destination> <texte>` valide l’identifiant de destination (0 à 255) et appelle `sender()`. La commande `send` reste disponible pour l’envoi de données brutes.
- `repeater <id_local>` valide l’identifiant local (1 à 254), appelle `id_set()` et active le relais en écoute continue. La commande `listen` désactive le relais et conserve l’écoute.
- À la réception, le programme appelle `decode_mess()`. Pour une trame LoRaMesh valide, il affiche le texte, la taille de la trame, les mesures radio (RSSI, SNR et temps d’émission), les identifiants de l’émetteur et du destinataire, le nombre de sauts restants et le tableau `repID`. Si le relais est actif, il tente ensuite de retransmettre la trame et affiche en hexadécimal les octets acceptés par le pilote pour le renvoi.
- En cas de CRC incorrect, le programme affiche le CRC reçu, le CRC attendu et la trame en hexadécimal, puis écarte la trame. Après une transmission réussie, le mode relais remet automatiquement la radio en écoute.

---

## CRC

### Choix et implémentation du CRC

Afin de vérifier l'intégrité des trames échangées entre les nœuds du réseau LoRaMesh, nous avons intégré un mécanisme de détection d'erreurs basé sur un **CRC-16/CCITT-FALSE**.

Pour le calcul du CRC, nous utilisons la fonction `crc16_ccitt_false_calc()` fournie par RIOT OS (https://api.riot-os.org/group__sys__checksum__crc16__ccitt.html), accessible à travers la bibliothèque suivante:

```c
#include "checksum/crc16_ccitt.h"
```

Le CRC est calculé sur l'ensemble de l'en-tête et de la charge utile de la trame. Le résultat est stocké sur deux octets à la fin de celle-ci.

La structure générale d'une trame est donc la suivante:

| Champ | Taille |
|---|---:|
| En-tête | 10 octets |
| Charge utile | 0 à 30 octets |
| CRC | 2 octets |
| **Total** | **12 à 42 octets** |

### Calcul du CRC à l'émission

Dans la fonction `code_mess()`, après la sérialisation de l'en-tête et de la charge utile dans le tampon `frame`, le CRC est calculé sur les octets déjà sérialisés:

```c
size_t body_size = PROTOCOL_HEADER_SIZE + message->payload_size;

uint16_t crc = crc16_ccitt_false_calc(frame, body_size);
```

Les deux octets du CRC sont ensuite ajoutés à la fin de la trame, dans l'ordre *big-endian*, c'est-à-dire avec l'octet de poids fort en premier:

```c
frame[body_size] = (uint8_t)(crc >> 8);
frame[body_size + 1] = (uint8_t)crc;
```

Le CRC n'est pas stocké directement dans la structure `p_message`. Il est généré automatiquement lors de chaque encodage de la trame.

### Vérification du CRC à la réception

Dans la fonction `decode_mess()`, après la validation de la taille de la trame, le CRC reçu est reconstruit à partir de ses deux derniers octets:

```c
uint16_t received_crc =
    ((uint16_t)frame[body_size] << 8) | frame[body_size + 1];
```

Un nouveau CRC est ensuite calculé sur l'en-tête et la charge utile de la trame reçue, puis comparé au CRC transmis par l'émetteur :

```c
if (received_crc != crc16_ccitt_false_calc(frame, body_size)) {
    return -EBADMSG;
}
```

Si les deux valeurs sont