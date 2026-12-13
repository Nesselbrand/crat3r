# A03 – Beleuchtung und Schatten mit Vulkan

Der Einstieg liegt in [main.cpp](crat3r/src/a03/main.cpp). Die Shader stehen in [shaders/a03](crat3r/shaders/a03). Das CMake-Ziel `a03` übersetzt auch die Shader nach SPIR-V.

## Ablauf eines Bildes

`init` lädt die Szene und erzeugt die Ressourcen. Pro Bild aktualisiert die Oberfläche die Beleuchtung und die Szene berechnet die animierten Transformationen. Der Schattenpass ermittelt die nächstgelegenen Oberflächen aus Sicht der Sonne. Der Farbpass nutzt diese Tiefenwerte, die Kamera und die Materialdaten. Er zeichnet zuerst deckende Objekte und dann transparente Objekte von hinten nach vorne. Das Framework übernimmt die Ausgabe und die Synchronisation der gleichzeitig verarbeiteten Frames.

| Aufgabe | Umsetzung und Begründung |
|---|---|
| 3.1 | Position, UV und Normale liegen gemeinsam in einem Vertex. Location 2 liest die drei Normalenkomponenten über den Feldoffset. Die CPU bildet pro Objekt die invers transponierte 3×3-Teilmatrix, damit die Normale bei ungleichmäßiger Skalierung senkrecht bleibt. Zwei 4×4-Matrizen benötigen zusammen 128 Byte Push Constants. Der Fragmentshader normalisiert nach der Interpolation. Im ersten Commit bildet er die Normalen zur Kontrolle auf RGB von 0 bis 1 ab. |
| 3.2 | Die Kamera bestimmt die Blickrichtung. Das negative Vorzeichen der Sonnenrichtung liefert die Richtung zur Lichtquelle. Blinn-Phong kombiniert Umgebungslicht, den positiven Kosinus des Einfallswinkels und einen Glanzterm mit Exponent 100 für enge Reflexe. Diese Zwischenstufe ist im zweiten Commit enthalten. |
| 3.3 | Cook-Torrance ersetzt Blinn-Phong. GGX verteilt die Mikrofacetten, Smith mit Schlick-GGX modelliert ihre gegenseitige Abschattung und Schlick nähert die winkelabhängige Reflexion an. Die Grundreflexion geht mit zunehmendem Metallanteil von 0,04 zur Materialfarbe über. Die minimale Rauheit 0,045 begrenzt Spitzen bei ideal glatten Flächen. |
| 3.4 | `shadow.vert` benötigt nur Position und Sonnen-MVP. Die 2048×2048 große D32-Karte speichert nur deckende Flächen. Im Farbpass liefert die Division durch w die Lichtkoordinaten. Nur xy wird von −1…1 nach 0…1 umgerechnet, da Vulkan bereits Tiefen von 0 bis 1 verwendet. Der Receiver Plane Depth Bias reduziert die Selbstverschattung beim PCF-Vergleich. Außerhalb der Karte bleibt die Sonne sichtbar. |
| 3.5 | PCF vergleicht neun Tiefen in einem 3×3-Feld. Der Abstand entspricht einem Texel laut `textureSize`. Der Mittelwert der Vergleiche gewichtet nur das direkte Sonnenlicht. |
| 3.6 | Daytime verwendet die Sonne und keine Punktlichter. Nighttime aktiviert acht Punktlichter und senkt das Umgebungslicht. Für Abstand d unter Radius r gilt `(1 − (d/r)⁴)² / (1 + d²)`. Außerhalb entfällt der Beitrag. Jedes Licht verwendet dieselbe BRDF ohne Sonnenschatten. Die Farbe verwendet je acht Bits für Rot, Grün und Blau. |
| 3.7 | Farbe und Tiefe des Hauptpasses verwenden acht Samples pro Pixel. Der Subpass fasst die Farbwerte im einfach abgetasteten Ziel zusammen. Die GPU muss 8× MSAA für beide Formate unterstützen. Bei Größenänderungen entstehen Framebuffer, Bildressourcen und Kachelpuffer neu. |
| 3.8 | Die CPU zerlegt das Bild in 16×16 Pixel große Kacheln. Bei 1920×1080 entstehen 120×68 Masken mit je vier Byte. Die letzte Zeile deckt auch die übrigen acht Pixel ab. Der Shader wertet nur die gesetzten Bits aus. Mit **Tile light count** zeigt Blau keine und Rot alle aktiven Punktlichter an. |

### Receiver Plane Depth Bias (3.4 und 3.5)

Auf einer geneigten Fläche hat jedes der neun PCF-Texel eine andere Tiefe. Vergleicht man alle mit der Tiefe des Fragments, kann die Fläche sich selbst beschatten (Shadow Acne). In [forward.frag](crat3r/shaders/a03/forward.frag) bestimmt `visibility()` aus den Bildschirmableitungen `dFdx` und `dFdy` die lokale Ebene der Fläche im Lichtkoordinatensystem. Das Skalarprodukt aus Tiefensteigung und Versatz zum jeweiligen Texelzentrum ergibt die Korrektur für jede Probe.

Die Werte wurden an der Straßenbahn und ihren Kontaktschatten visuell abgestimmt. Dabei ist `size.x` die Breite der Schattenkarte (2048 Texel).

- **Restbias** von `0.06 / size.x` (rund 0,000029) gleicht kleine Präzisionsfehler aus. Der geringe Abzug von der korrigierten Tiefe hält den Schatten dicht am Objekt und begrenzt Peter Panning.
- **Korrekturgrenze** von `±10 / size.x` lässt genug Spielraum für die steile Dachrundung und begrenzt extreme Tiefensprünge bei streifendem Licht.
- **Schwellwert** `plane.z <= 1e-8` schließt von der Sonne abgewandte oder nahezu parallel zu den Lichtstrahlen liegende Flächen vom direkten Sonnenlicht aus. So vermeidet der Shader auch eine instabile Division durch fast null.

### Wie die Lichtauswahl funktioniert

Die Zeilen der Kamera-Projektionsmatrix inklusive Ansicht liefern x, y und w im Clipraum. Für eine Spalte mit Grenzen a und b gelten die beiden Bedingungen `x − a·w ≥ 0` und `b·w − x ≥ 0`. Analog entstehen die Ebenen der Bildzeilen. Eine Lichtkugel entfällt, wenn ihr Mittelpunkt weiter als ihr Radius außerhalb einer Ebene liegt. Die Multiplikation des Radius mit der Länge der Ebenennormalen spart die Normierung.

Die Schnittmenge der Spalten- und Zeilenmaske ergibt die Kachelmaske. Der Test ist konservativ. An Ecken können zusätzliche Kandidaten bleiben, die der genaue Abstandstest im Shader verwirft. Die Sonne bleibt unabhängig von der Maske. Diese Variante braucht keinen Tiefenvorpass. Beim Vergleich der Nachtansicht mit allen acht Lichtern ergaben sich bei festem Animationsschritt in Frame 30 außerhalb der Oberfläche keine abweichenden Pixel.

## Curveball 3.8 – Forward+ im Programmablauf

Die CPU berechnet pro Frame, welche Punktlichter eine Kachel erreichen können. Der Fragmentshader prüft anschließend nur diese Kandidaten. Den Code findet man in [main.cpp](crat3r/src/a03/main.cpp) und [forward.frag](crat3r/shaders/a03/forward.frag).

### Puffer anlegen und freigeben

- `tileCount(pixels)` rundet die Division durch `TILE_SIZE` mit `(pixels + TILE_SIZE - 1) / TILE_SIZE` auf. Dadurch erhalten auch unvollständige Randkacheln einen gültigen Eintrag.
- `createTileBuffers()` legt nach der Vergabe der Frame-Sets je Frame einen Storage Buffer an. Bei 1920×1080 sind das 120 × 68 × 4 = 32 640 Byte. `FrameData::tiles` hält den Puffer, `tileData` die dauerhaft gemappte CPU-Adresse. Set 1, Binding 3 verweist auf den gesamten Bereich.
- `freeTileBuffers()` hebt die Speicherabbildung auf und gibt die Puffer frei. Beim Ändern der Fenstergröße wartet das Framework auf die Queue. Danach ersetzt die Anwendung die Puffer und aktualisiert Binding 3 für die neue Auflösung. Beim Beenden entfällt die Neuanlage.

### Lichtmasken berechnen

1. `buildUi()` bestimmt die Zahl aktiver Lichter und den Zustand von **Tile light count**. `updateFrameUniformBuffer()` füllt Kamera- und Lichtdaten und ruft vor dem Kopieren der Uniform-Daten `updateTiles()` für den aktuellen Frame auf.
2. `updateTiles()` setzt `tileColumns`, `tileSize` und `showTiles` für den Shader. Ohne Punktlichter löscht die Funktion alle Masken, damit nach einem Wechsel zum Tag keine Nachtlichter aktiv bleiben.
3. Die lokale Funktion `slice()` übersetzt die beiden Pixelgrenzen einer Spalte oder Zeile in normierte Koordinaten. Durch Transponieren von `viewProj` sind die Matrixzeilen als GLM-Vektoren zugänglich. Aus ihnen entstehen die beiden Begrenzungsebenen im Weltraum.
4. `intersectLights()` prüft pro Ebene die Lichtkugeln wie oben beschrieben. Für jeden möglichen Treffer setzt die Funktion Bit `i` mit `1u << i`. Eine 32-Bit-Maske genügt für die acht Lichter. Ein `static_assert` begrenzt die Kapazität auf 32.
5. `slice()` verknüpft die Masken beider Ebenen mit bitweisem UND. `updateTiles()` berechnet jede Spaltenmaske einmal und kombiniert sie zeilenweise mit der aktuellen Zeilenmaske. So benötigt die CPU bei 120×68 Kacheln nur 376 Ebenentests pro Licht statt 32 640. Die Ergebnisse schreibt sie direkt in `tileData`.

### Lichtmasken auswerten

Der Shader teilt `gl_FragCoord.xy` ganzzahlig durch die Kachelgröße. Der Index `tile.y * tileColumns + tile.x` entspricht der Schreibreihenfolge auf der CPU. Bei einer Spaltenmaske `0101` und einer Zeilenmaske `0110` bleibt `0100` übrig. Damit prüft der Shader nur Licht 2, gezählt ab 0.

`findLSB(mask)` liefert den Index des niedrigsten gesetzten Bits. `mask &= mask - 1u` entfernt genau dieses Bit. Für jeden Kandidaten prüft der Shader den Radius und berechnet innerhalb des Radius die Abschwächung und den Beitrag mit `evaluateLight()`. Die Schleife endet bei Maske 0. Die Sonne wird separat ausgewertet. Im Debugmodus zeigt `bitCount(mask)` die Zahl der **Kandidaten vor dem Radiusvergleich** relativ zur Zahl aktiver Lichter.

## Daten zwischen CPU und GPU

Set 0 wechselt pro Material, Set 1 pro Frame. Ein eigener Puffersatz je gleichzeitig verarbeitetem Frame verhindert, dass die CPU noch gelesene Daten überschreibt.

| Set / Binding | Inhalt und Parameterwahl |
|---|---|
| 0 / 0 | Materialtextur mit linearem Filter und Wiederholung für UVs außerhalb des Einheitsquadrats. |
| 0 / 1 | Basisfarbe mit Alpha, Texturflag, Metallanteil und Rauheit an Bytepositionen 0, 16, 20 und 24. |
| 1 / 0 | Der Vertexshader sieht ab Byte 0 die beiden Projektionsmatrizen für Kamera und Sonne, insgesamt 128 Byte. |
| 1 / 1 | Der Fragmentbereich desselben Puffers beginnt durch `alignas(256)` bei Byte 256. Damit erfüllt der Offset auch eine geforderte 256-Byte-Ausrichtung. Die Länge ist die Strukturgröße abzüglich des Offsets. Drei vec4 enthalten Kamera und Umgebungsstärke, Sonnenrichtung sowie Sonnenfarbe und Intensität. Ab Byte 304 folgen acht Lichter mit je 32 Byte. Ab Byte 560 folgen Lichtzahl, Spaltenzahl, Kachelgröße und Anzeigeoption. |
| 1 / 2 | Sampler und Tiefenansicht der Schattenkarte im schreibgeschützten Layout. |
| 1 / 3 | Nur lesbarer Storage Buffer mit einer 32-Bit-Maske je Kachel in Zeilenreihenfolge. Die Größe richtet sich nach dem Renderziel. |

## Vulkan-Aufrufe in main.cpp

Die Erzeugungsfunktionen verwenden das logische Gerät der Anwendung. `nullptr` für die Allocation Callbacks überlässt Vulkan die Host-Speicherverwaltung. `VK_CHECK` prüft Rückgabewerte. Die folgenden Tabellen beschreiben die direkt verwendeten Aufrufe.

### Ressourcen und Pipeline

| Funktion | Zweck und Parameter |
|---|---|
| `vkCreateRenderPass` | Definiert je einen Grafik-Subpass. Im Schattenpass sichern zwei externe Abhängigkeiten das Lesen im Fragmentshader gegen frühe und späte Tiefenschreibzugriffe in beiden Richtungen. CLEAR beginnt bei freier Tiefe, STORE erhält die Schattenkarte. Im Hauptpass genügt STORE für das aufgelöste Bild. |
| `vkCreateFramebuffer` | Ordnet die Views nach Attachment-Index zu. Der Hauptpass verwendet Farbe, Tiefe und Resolve-Ziel in Fenstergröße. Der Schattenpass erhält nur die Tiefenansicht in Kartengröße. Eine Ebene genügt für 2D. |
| `vkCreateImageView` | Wählt bei jedem 2D-Bild die Farb- oder Tiefenkomponente und jeweils genau die vorhandene Mip-Stufe und Ebene ab Index 0. |
| `vkCreateSampler` | Materialfarben werden linear interpoliert. Für Schatten liefert NEAREST einzelne Tiefen für den manuellen Vergleich. Ein weißer Rand entspricht Tiefe 1 und vermeidet dunkle Ränder. |
| `vkCreateDescriptorSetLayout` | Legt Typ, Binding und lesende Shaderstufe fest. Je Binding genügt ein Deskriptor, weil das Lichtarray im Puffer liegt. |
| `vkCreateDescriptorPool` | Für M Materialien und F Frames sind M+F Sets, M+2F Uniform-Deskriptoren, M+F kombinierte Bildsampler und F Storage-Deskriptoren nötig. |
| `vkAllocateDescriptorSets` | Reserviert aus dem gemeinsamen Pool die Materialsets und je Frame ein Set mit dem passenden Layout. |
| `vkUpdateDescriptorSets` | Verknüpft Bindings mit Pufferbereichen oder Bildansichten samt Sampler. Die Kachelbindung wird nach einer Größenänderung neu geschrieben. Es sind keine Deskriptorkopien nötig. |
| `vkCreatePipelineLayout` | Der Farbpass erhält beide Sets und 128 Byte Vertex-Push-Constants ab Offset 0. Für die Schatten reichen 64 Byte für eine Matrix ohne Sets. |
| `vkCreateShaderModule` | Übergibt den SPIR-V-Code als 32-Bit-Wörter und seine Länge in Byte. Die Stufen verwenden den Einstiegspunkt `main`. |
| `vkCreateGraphicsPipelines` | Erstellt jeweils eine Pipeline für Subpass 0. Dreieckslisten entsprechen den Mesh-Indizes. LESS wählt nähere Oberflächen. Der Schattenpass benötigt nur die Vertexstufe und ein Sample. Der Farbpass nutzt beide Stufen, Alpha-Blending und acht Samples. |

### Befehle im Command Buffer

| Funktion | Zweck und Parameter |
|---|---|
| `vkCmdBeginRenderPass` | Startet den zugehörigen Framebuffer über seine gesamte Fläche. Tiefe 1 lässt nähere Fragmente passieren. Die Hintergrundfarbe hängt vom Tagesmodus ab. INLINE zeichnet direkt im aktuellen Command Buffer auf. |
| `vkCmdSetViewport` | Bildet auf die jeweilige Zielgröße und den Tiefenbereich 0 bis 1 ab. Ein Viewport an Index 0 genügt. |
| `vkCmdSetScissor` | Begrenzt die Ausgabe auf das vollständige Zielrechteck ab (0,0). |
| `vkCmdBindPipeline` | Aktiviert am Grafik-Bindepunkt die zum laufenden Pass passende Pipeline. |
| `vkCmdSetDepthWriteEnable` | Aktiviert Tiefenschreiben für Schatten und deckende Objekte. Transparente Objekte testen die Tiefe weiterhin, verändern sie aber nicht. |
| `vkCmdBindDescriptorSets` | Bindet jeweils ein Set am Index 0 oder 1. Die festen Deskriptorbereiche benötigen keine dynamischen Offsets. |
| `vkCmdPushConstants` | Kopiert die objektabhängigen Matrizen ab Offset 0 mit der Größe der jeweiligen Struktur an die Vertexstufe. |
| `vkCmdBindVertexBuffers` | Bindet einen gemeinsam gepackten Vertexpuffer ab Byte 0 an Binding 0. Der Abstand entspricht der Größe von `Scene::Vertex`. |
| `vkCmdBindIndexBuffer` | Liest ab Byte 0 die 32-Bit-Indizes des Meshs. |
| `vkCmdDrawIndexed` | Zeichnet alle Indizes einmal. Startindex, Vertexversatz und erste Instanz sind 0, weil jedes Mesh eigene Puffer besitzt. |
| `vkCmdEndRenderPass` | Schließt den Pass ab und führt die definierten Layoutübergänge sowie gegebenenfalls das Resolve aus. |
| `vkCmdCopyBuffer` | Kopiert die vollständige zusammenhängende Upload-Region aus dem Staging-Puffer in den gerätelokalen Zielpuffer. |
| `vkCmdCopyBufferToImage` | Überträgt die Textur als eine Farbregion in das Transferziel. Der Image-Helfer wechselt danach ins lesbare Layout. |

### Speicher und Freigabe

`Buffer::init` und `Image::init` verwenden den Vulkan Memory Allocator (VMA). Gerätelokaler Speicher eignet sich für Bilder und statische Geometrie. HOST_VISIBLE erlaubt CPU-Zugriff auf Upload-, Frame- und Kacheldaten. HOST_COHERENT erspart explizites Flushen. `vmaMapMemory` liefert zur jeweiligen Allokation einen CPU-Zeiger. `vmaUnmapMemory` beendet den Zugriff vor der Freigabe durch `deinit`.

| Funktion                       | Zeitpunkt und Grund                                                                            |
| ------------------------------ | ---------------------------------------------------------------------------------------------- |
| `vkDestroyShaderModule`        | Nach der Pipeline-Erzeugung werden die einzelnen Module nicht mehr gebraucht.                  |
| `vkDestroyFramebuffer`         | Gibt den Container vor seinen Bildansichten frei, auch bei Größenänderungen.                   |
| `vkDestroyImageView`           | Entfernt die Ansicht vor dem zugehörigen Bild.                                                 |
| `vkDestroySampler`             | Gibt die Filterzustände für Material und Schatten nach der letzten Nutzung frei.               |
| `vkDestroyDescriptorPool`      | Gibt alle aus diesem Pool reservierten Sets gemeinsam frei.                                    |
| `vkDestroyDescriptorSetLayout` | Entfernt die Material- und Frame-Beschreibungen, sobald keine neuen Sets mehr benötigt werden. |
| `vkDestroyPipeline`            | Gibt die beiden kompilierten Grafikpipelines nach der letzten Ausführung frei.                 |
| `vkDestroyPipelineLayout`      | Gibt die jeweilige Schnittstelle für Sets und Push Constants frei.                             |
| `vkDestroyRenderPass`          | Entfernt die Passbeschreibung nach dem zugehörigen Framebuffer und der Pipeline.               |

## Vulkan-Strukturen und Feldwahl

Die folgenden Tabellen ergänzen die Funktionsübersicht. Sie behandeln die Strukturen in [main.cpp](crat3r/src/a03/main.cpp) einschließlich eingebetteter Typen sowie die beim Upload verwendeten Helfer [buffer.hpp](crat3r/src/common/buffer.hpp) und [image.hpp](crat3r/src/common/image.hpp).

### Wie ausgelassene Felder zu lesen sind

Bei den hier verwendeten C++-Aggregaten mit `{}` werden nicht angegebene skalare Felder mit 0 und Zeiger mit `nullptr` initialisiert. Das gilt auch für fehlende Felder am Ende einer positionsbasierten Initialisierung. Vulkan interpretiert diese Werte je nach Feld. Beispielsweise bedeutet `srcOffset = 0` den Pufferanfang, während `pViewports = nullptr` hier zulässig ist, weil der Viewport dynamisch gesetzt wird.

Wo vorhanden, benennt `sType` den konkreten Strukturtyp. `pNext` bleibt leer, weil die Aufrufe keine Erweiterungsstrukturen verketten. Nicht gesetzte Vulkan-`flags` bleiben 0, da keine zusätzlichen Erzeugungsoptionen gebraucht werden. Bei Paaren aus Anzahl und Zeiger gibt die Anzahl die tatsächlich verwendeten Array-Einträge an. Bei Anzahl 0 entfällt das Array. Handles wie `VkDevice` und `VkPipeline` verweisen auf Objekte und haben hier keine auszufüllenden Felder.

Jeder Listeneintrag nennt **Feld**, `Wert` und Begründung. Bei passabhängigen Wertepaaren steht der Hauptpass zuerst und der Schattenpass an zweiter Stelle. Vulkan-Konstanten sind zur besseren Lesbarkeit teilweise abgekürzt.

### Renderpass und Framebuffer

#### `VkAttachmentDescription` · `vkCreateRenderPass`

- **`format`** = `targetFormat / D32_SFLOAT` – Farbe und Resolve übernehmen das Zielformat, Tiefenbilder speichern 32-Bit-Fließkommazahlen.
- **`samples`** = `8 / 1` – Hauptfarbe und Haupttiefe nutzen 8× MSAA. Resolve und Schattenkarte brauchen jeweils einen Wert pro Pixel.
- **`loadOp`** = `CLEAR / DONT_CARE` – Der Pass löscht Farbe und Tiefe. Das Resolve überschreibt das Ziel vollständig.
- **`storeOp`** = `STORE / DONT_CARE` – Nur Resolve und Schattenkarte werden später gelesen. Die temporären MSAA-Werte dürfen entfallen.
- **`stencilLoadOp`, `stencilStoreOp`** = `DONT_CARE` – Die Formate benötigen keinen Stencil-Test.
- **`initialLayout`** = `UNDEFINED` – Alte Bildinhalte werden verworfen.
- **`finalLayout`** = `COLOR_ATTACHMENT_OPTIMAL / DEPTH_STENCIL_ATTACHMENT_OPTIMAL` – Die temporären Bilder bleiben im jeweiligen Attachment-Layout.
- **`finalLayout`** = `SHADER_READ_ONLY_OPTIMAL / DEPTH_STENCIL_READ_ONLY_OPTIMAL` – Das Framework liest die aufgelöste Farbe, der Fragmentshader die Schattentiefe.

#### `VkAttachmentReference` · `vkCreateRenderPass`

- **`attachment`** = `0 / 1 / 2` – Im Hauptpass stehen die Indizes für Farbe, Tiefe und Resolve. Im Schattenpass bezeichnet 0 die Tiefe.
- **`layout`** = `COLOR_ATTACHMENT_OPTIMAL / DEPTH_STENCIL_ATTACHMENT_OPTIMAL` – Während des Subpasses verwenden Farbe und Resolve das Farblayout, beide Tiefenbilder das Tiefenlayout.

#### `VkSubpassDescription` · `vkCreateRenderPass`

- **`pipelineBindPoint`** = `GRAPHICS` – Beide Subpässe rasterisieren Dreiecke.
- **`colorAttachmentCount`** = `1 / 0` – Nur der Hauptpass erzeugt Farbe.
- **`pColorAttachments`** = `&colorAttachmentRef / nullptr` – Der Schattenpass braucht keine Farbreferenz.
- **`pResolveAttachments`** = `&resolveRef / nullptr` – Nur der Hauptpass muss MSAA-Samples zusammenfassen.
- **`pDepthStencilAttachment`** = `&depthAttachmentRef / &ref` – Beide Pässe testen die Tiefe.
- **`inputAttachmentCount`, `preserveAttachmentCount`** = `0` – Es gibt keinen weiteren Subpass. Die Schattenkarte wird als Textur gelesen.
- **`pInputAttachments`, `pPreserveAttachments`** = `nullptr` – Bei Anzahl 0 sind keine Listen erforderlich.

#### `VkSubpassDependency` · `vkCreateRenderPass`

- **`srcSubpass`, `dstSubpass`** = `EXTERNAL → 0` – Der Hauptpass wartet auf frühere Schreibzugriffe. Der Schattenpass wartet auf vorherige Texturzugriffe.
- **`srcSubpass`, `dstSubpass`** = `0 → EXTERNAL` – Der Schattenpass stellt die neue Tiefe für den Farbpass bereit.
- **`srcStageMask`, `dstStageMask`** = `COLOR_ATTACHMENT_OUTPUT bzw. EARLY_FRAGMENT_TESTS + LATE_FRAGMENT_TESTS` – Im Hauptpass ordnen zwei Abhängigkeiten Farb- und Tiefenschreibzugriffe getrennt.
- **`srcAccessMask`, `dstAccessMask`** = `COLOR_ATTACHMENT_WRITE bzw. DEPTH_STENCIL_ATTACHMENT_WRITE` – Im Hauptpass wird jeweils derselbe Schreibzugriff auf beiden Seiten synchronisiert.
- **`srcStageMask`, `dstStageMask`** = `FRAGMENT_SHADER ↔ EARLY_FRAGMENT_TESTS + LATE_FRAGMENT_TESTS` – Für die Schattenkarte wechseln sich Fragmentshader und Tiefentests ab.
- **`srcAccessMask`, `dstAccessMask`** = `SHADER_READ ↔ DEPTH_STENCIL_ATTACHMENT_WRITE` – Die beiden Richtungen schützen das Lesen vor zu frühem Überschreiben und das Schreiben vor zu frühem Lesen.
- **`dependencyFlags`** = `0` – Licht- und Kameraprojektion unterscheiden sich. Eine Beschränkung auf dieselbe Bildschirmregion wäre ungeeignet.

#### `VkRenderPassCreateInfo` · `vkCreateRenderPass`

- **`attachmentCount`** = `3 / 1` – Der Hauptpass verwendet Farbe, Tiefe und Resolve, der Schattenpass nur Tiefe.
- **`pAttachments`** = `attachments.data() / &depth` – Die Reihenfolge bestimmt die Attachment-Indizes.
- **`subpassCount`** = `1` – Pro Pass genügt ein Zeichenschritt.
- **`pSubpasses`** = `&subpass` – Verknüpft die beschriebenen Attachments mit diesem Zeichenschritt.
- **`dependencyCount`** = `2` – Der Hauptpass trennt Farbe und Tiefe, der Schattenpass Ein- und Ausgang.
- **`pDependencies`** = `dependencies.data() / deps.data()` – Übergibt die beiden passenden Synchronisationsregeln.

#### `VkFramebufferCreateInfo` · `vkCreateFramebuffer`

- **`renderPass`** = `m_renderPass / m_shadowPass` – Der Pass bestimmt Formate und Samplezahlen.
- **`attachmentCount`** = `3 / 1` – Die Zahl der Views muss zur Passbeschreibung passen.
- **`pAttachments`** = `attachments.data() / &m_shadowView` – Bindet die konkreten Views in der Reihenfolge des Passes.
- **`width`, `height`** = `Renderzielgröße / 2048 × 2048` – Die Abmessungen entsprechen den verwendeten Bildern.
- **`layers`** = `1` – Eine Ebene genügt für 2D.

### Deskriptoren und Shader-Schnittstelle

#### `VkDescriptorSetLayoutBinding` · `vkCreateDescriptorSetLayout`

- **`binding`** = `0–1 / 0–3` – Material und Frame nummerieren ihre Bindings jeweils ab 0.
- **`descriptorType`** = `COMBINED_IMAGE_SAMPLER / UNIFORM_BUFFER / STORAGE_BUFFER` – Die Shader lesen Texturen, feste Parameterblöcke oder die größenabhängigen Kachelmasken.
- **`descriptorCount`** = `1` – Ein Binding verweist jeweils auf eine Ressource. Das Lichtarray liegt innerhalb eines Puffers.
- **`stageFlags`** = `VERTEX_BIT / FRAGMENT_BIT` – Nur die Vertexstufe liest die Matrizen. Die übrigen Bindings gehören zur Fragmentstufe.
- **`pImmutableSamplers`** = `nullptr` – Der Sampler wird beim Schreiben des Sets gewählt.

#### `VkDescriptorSetLayoutCreateInfo` · `vkCreateDescriptorSetLayout`

- **`bindingCount`** = `2 / 4` – Das Material hat zwei Bindings, der Frame vier.
- **`pBindings`** = `layoutBindings.data() / bindings.data()` – Übergibt die Beschreibungen für das jeweilige Set.

#### `VkDescriptorPoolSize` · `vkCreateDescriptorPool`

- **`type`** = `UNIFORM_BUFFER / COMBINED_IMAGE_SAMPLER / STORAGE_BUFFER` – Jede Deskriptorart benötigt ein eigenes Budget.
- **`descriptorCount`** = `M + 2F / M + F / F` – Bei M Materialien und F Frames benötigt jedes Material einen Uniform-Puffer und einen Sampler. Jeder Frame benötigt zwei Uniform-Bereiche, einen Sampler und einen Kachelpuffer.

#### `VkDescriptorPoolCreateInfo` · `vkCreateDescriptorPool`

- **`maxSets`** = `M + F` – Pro Material und Frame wird ein Set angelegt.
- **`poolSizeCount`** = `3` – Der Pool enthält drei Deskriptorarten.
- **`pPoolSizes`** = `poolSizes.data()` – Übergibt das Budget je Art.
- **`flags`** = `0` – Die Sets werden gemeinsam mit dem Pool freigegeben. Eine Einzelfreigabe ist überflüssig.

#### `VkDescriptorSetAllocateInfo` · `vkAllocateDescriptorSets`

- **`descriptorPool`** = `m_descriptorPool` – Beide Set-Arten stammen aus demselben Pool.
- **`descriptorSetCount`** = `numMaterials / 1` – Die Materialsets entstehen gemeinsam, die Frame-Sets einzeln direkt in frame.set.
- **`pSetLayouts`** = `layouts.data() / &m_frameLayout` – Für jedes angeforderte Set ist ein Layout erforderlich.

#### `VkDescriptorBufferInfo` · `vkUpdateDescriptorSets`

- **`buffer`** = `Material-, Frame- oder Kachelpuffer` – Das Handle bestimmt die Datenquelle.
- **`offset`** = `0 / offsetof(FrameUniformBuffer, cameraAmbient)` – Nur die Fragmentdaten beginnen innerhalb des Frame-Puffers bei Byte 256.
- **`range`** = `VK_WHOLE_SIZE` – Das Material belegt den gesamten Materialpuffer.
- **`range`** = `2 * sizeof(glm::mat4)` – Die Vertexstufe benötigt genau 128 Byte für beide Matrizen.
- **`range`** = `sizeof(FrameUniformBuffer) - offset` – Die Fragmentstufe liest ab der Kamera bis zum Strukturende.
- **`range`** = `bytes` – Die Kachelmaske benötigt vier Byte je Kachel.

#### `VkDescriptorImageInfo` · `vkUpdateDescriptorSets`

- **`sampler`** = `m_textureSampler / m_shadowSampler` – Materialfarben werden interpoliert, Tiefen einzeln verglichen.
- **`imageView`** = `m_textureImageViews[index] / m_shadowView` – Bei fehlender Textur belegt View 0 das Binding. hasTexture verhindert das Abtasten.
- **`imageLayout`** = `SHADER_READ_ONLY_OPTIMAL / DEPTH_STENCIL_READ_ONLY_OPTIMAL` – Das Feld beschreibt das erwartete Layout beim Lesen. Der Layoutwechsel erfolgt separat.

#### `VkWriteDescriptorSet` · `vkUpdateDescriptorSets`

- **`dstSet`** = `m_materialDescriptorSets[i] / frame.set` – Wählt das Material oder den aktuellen Frame.
- **`dstBinding`** = `0–1 / 0–3` – Der Index entspricht dem Binding im jeweiligen Layout.
- **`dstArrayElement`** = `0` – Der einzelne Deskriptor steht am Anfang.
- **`descriptorCount`** = `1` – Jeder Schreibvorgang aktualisiert ein Binding.
- **`descriptorType`** = `Typ aus dem Layout` – Bestimmt, welche Daten Vulkan auswertet.
- **`pImageInfo`** = `&imageInfo / &shadow / nullptr` – Nur Bildsampler benötigen Bildinformationen.
- **`pBufferInfo`** = `&bufferInfo / &vertex / &fragment / &buffer / nullptr` – Nur Pufferdeskriptoren benötigen einen Bytebereich.
- **`pTexelBufferView`** = `nullptr` – Es gibt keine Texelbuffer.

#### `VkPushConstantRange` · `vkCreatePipelineLayout`

- **`stageFlags`** = `VK_SHADER_STAGE_VERTEX_BIT` – Nur der Vertexshader verarbeitet die Objektmatrizen.
- **`offset`** = `0` – Der Datenblock beginnt am Anfang des Push-Constant-Bereichs.
- **`size`** = `128 / 64 Byte` – Der Hauptpass übergibt zwei Matrizen, der Schattenpass eine. vkCmdPushConstants verwendet denselben Bereich.

#### `VkPipelineLayoutCreateInfo` · `vkCreatePipelineLayout`

- **`setLayoutCount`** = `2 / 0` – Der Farbpass braucht Material und Frame. Für den Schattenpass genügt die Sonnen-MVP.
- **`pSetLayouts`** = `setLayouts.data() / nullptr` – Die Reihenfolge legt Set 0 und 1 fest. Ohne Sets entfällt die Liste.
- **`pushConstantRangeCount`** = `1` – Die Matrizen bilden einen zusammenhängenden Block.
- **`pPushConstantRanges`** = `&pushConstant / &range` – Verweist auf den zum Pass passenden Bereich.

#### `VkShaderModuleCreateInfo` · `vkCreateShaderModule`

- **`codeSize`** = `code.size()` – Vulkan erwartet die Dateigröße in Byte.
- **`pCode`** = `reinterpret_cast<const uint32_t*>(code.data())` – Übergibt SPIR-V als Folge von 32-Bit-Wörtern. Die Pipeline bestimmt später die Shaderstufe.

### Grafikpipeline mit `vkCreateGraphicsPipelines`

#### `VkPipelineShaderStageCreateInfo`

- **`stage`** = `VERTEX_BIT / FRAGMENT_BIT` – Ordnet das Modul der jeweiligen Shaderstufe zu.
- **`module`** = `vertShaderModule / fragShaderModule` – Wählt den kompilierten Shader.
- **`pName`** = `"main"` – Beide GLSL-Shader verwenden diesen Einstiegspunkt.
- **`pSpecializationInfo`** = `nullptr` – Es gibt keine Spezialisierungskonstanten.

#### `VkVertexInputBindingDescription`

- **`binding`** = `0` – Entspricht dem Slot in vkCmdBindVertexBuffers.
- **`stride`** = `sizeof(Scene::Vertex)` – Der Abstand zum nächsten Vertex enthält auch mögliche Füllbytes.
- **`inputRate`** = `VERTEX` – Jeder Vertex liefert eigene Attribute. Es gibt keine Instanzattribute.

#### `VkVertexInputAttributeDescription`

- **`location`** = `0 / 1 / 2` – Ordnet Position, UV und Normale den Shader-Eingängen zu.
- **`binding`** = `0` – Alle Attribute liegen im selben Datenstrom.
- **`format`** = `R32G32B32_SFLOAT / R32G32_SFLOAT` – Position und Normale haben drei Float-Komponenten, UV hat zwei.
- **`offset`** = `offsetof(Scene::Vertex, pos / uv / normal)` – Der tatsächliche Feldversatz berücksichtigt die Speicheranordnung des Vertex.

#### `VkPipelineVertexInputStateCreateInfo`

- **`vertexBindingDescriptionCount`** = `1` – Ein Datenstrom enthält alle Attribute.
- **`pVertexBindingDescriptions`** = `bindingDescriptions.data()` – Beschreibt den gemeinsamen Vertexpuffer.
- **`vertexAttributeDescriptionCount`** = `3 / 1` – Nur der Hauptpass benötigt UV und Normale zusätzlich zur Position.
- **`pVertexAttributeDescriptions`** = `attributeDescriptions.data()` – Die Position steht zuerst, sodass beide Pässe dieselbe Liste nutzen können.

#### `VkPipelineInputAssemblyStateCreateInfo`

- **`topology`** = `TRIANGLE_LIST` – Je drei Indizes bilden ein Dreieck.
- **`primitiveRestartEnable`** = `false` – Die Indexliste enthält keine Neustartmarken.

#### `VkPipelineViewportStateCreateInfo`

- **`viewportCount`, `scissorCount`** = `1` – Jeder Pass verwendet einen Viewport und ein Begrenzungsrechteck.
- **`pViewports`, `pScissors`** = `nullptr` – Der Command Buffer setzt beide Werte dynamisch für die jeweilige Zielgröße.

#### `VkPipelineRasterizationStateCreateInfo`

- **`depthClampEnable`** = `false` – Die normale Tiefenbegrenzung bleibt aktiv.
- **`rasterizerDiscardEnable`** = `false` – Die Dreiecke sollen Fragmente erzeugen.
- **`polygonMode`** = `FILL` – Die Flächen werden vollständig gefüllt.
- **`cullMode`** = `BACK_BIT` – Rückseiten werden verworfen.
- **`frontFace`** = `COUNTER_CLOCKWISE` – Gegen den Uhrzeigersinn angeordnete Eckpunkte definieren Vorderseiten.
- **`depthBiasEnable`** = `false` – Der Fragmentshader korrigiert die Vergleichstiefe pro Schattenprobe.
- **`depthBiasConstantFactor`, `depthBiasClamp`, `depthBiasSlopeFactor`** = `0` – Bei deaktiviertem Rasterizer-Bias ignoriert Vulkan diese Felder.
- **`lineWidth`** = `1.0` – Die Pipeline benötigt keine breiten Linien.

#### `VkPipelineMultisampleStateCreateInfo`

- **`rasterizationSamples`** = `MSAA_SAMPLES / VK_SAMPLE_COUNT_1_BIT` – Die Samplezahl muss zu den Farb- und Tiefenbildern des Passes passen.
- **`sampleShadingEnable`** = `false` – MSAA benötigt hier keine erzwungene Shader-Auswertung je Sample.
- **`minSampleShading`** = `0` – Ohne Sample Shading wird der Mindestanteil ignoriert.
- **`pSampleMask`** = `nullptr` – Alle Samples sind freigegeben.
- **`alphaToCoverageEnable`, `alphaToOneEnable`** = `false` – Das Materialalpha bleibt für das Blending erhalten.

#### `VkPipelineDepthStencilStateCreateInfo`

- **`depthTestEnable`** = `true` – Verdeckte Fragmente sollen den Test nicht bestehen.
- **`depthWriteEnable`** = `true` – Der Command Buffer überschreibt diesen dynamischen Zustand für transparente Objekte mit false.
- **`depthCompareOp`** = `LESS` – Kleinere Tiefen liegen näher an der Kamera oder der Sonne.
- **`depthBoundsTestEnable`** = `false` – Ein zusätzlicher Tiefenbereich ist unnötig.
- **`minDepthBounds`, `maxDepthBounds`** = `0` – Ohne Bereichstest ignoriert Vulkan beide Grenzen.
- **`stencilTestEnable`** = `false` – Die Tiefenbilder verwenden keinen Stencil-Test.
- **`front`, `back`** = `{}` – Beide VkStencilOpState-Strukturen bleiben ohne Stencil-Test ungenutzt.

#### `VkPipelineColorBlendAttachmentState`

- **`blendEnable`** = `true` – Transparente Flächen werden mit dem Hintergrund gemischt.
- **`srcColorBlendFactor`** = `SRC_ALPHA` – Die Deckkraft gewichtet die neue Farbe.
- **`dstColorBlendFactor`** = `ONE_MINUS_SRC_ALPHA` – Der sichtbare Hintergrund erhält den übrigen Anteil.
- **`colorBlendOp`** = `ADD` – Addiert die gewichteten Farbanteile.
- **`srcAlphaBlendFactor`, `dstAlphaBlendFactor`** = `ZERO / ONE` – Das neue Alpha hätte keinen Anteil, das bisherige bliebe erhalten.
- **`alphaBlendOp`** = `ADD` – Addiert die gewichteten Alphawerte.
- **`colorWriteMask`** = `R + G + B` – Nur RGB wird geschrieben. Der Alphakanal bleibt unverändert.

#### `VkPipelineColorBlendStateCreateInfo`

- **`logicOpEnable`** = `false` – Für die Farbmischung genügt Alpha-Blending.
- **`logicOp`** = `0` – Ohne logische Verknüpfung wird der Wert ignoriert.
- **`attachmentCount`** = `1` – Nur die Farbausgabe benötigt Blending. Das Resolve-Ziel hat keinen eigenen Blendzustand.
- **`pAttachments`** = `&colorBlendAttachment` – Verweist auf die Mischregel der Farbausgabe.
- **`blendConstants`** = `{0, 0, 0, 0}` – Die verwendeten Blendfaktoren benötigen keine Konstanten.

#### `VkPipelineDynamicStateCreateInfo`

- **`dynamicStateCount`** = `3` – Drei Zustände ändern sich beim Zeichnen.
- **`pDynamicStates`** = `dynamicStates.data()` – VIEWPORT und SCISSOR folgen der Zielgröße. DEPTH_WRITE_ENABLE wechselt bei Transparenz.

#### `VkGraphicsPipelineCreateInfo`

- **`stageCount`** = `2 / 1` – Im Schattenpass genügt die Vertexstufe.
- **`pStages`** = `shaderStages.data()` – Der Vertexshader steht zuerst, der Fragmentshader folgt nur im Hauptpass.
- **`pVertexInputState`** = `&vertexInputInfo` – Legt Datenstrom und Attribute fest.
- **`pInputAssemblyState`** = `&inputAssembly` – Gruppiert die Indizes zu Dreiecken.
- **`pTessellationState`** = `nullptr` – Die Szene verwendet keine Patches.
- **`pViewportState`** = `&viewportState` – Legt die Zahl von Viewports und Scissors fest.
- **`pRasterizationState`** = `&rasterizer` – Bestimmt Füllung und Rückseitenbehandlung.
- **`pMultisampleState`** = `&multisampling` – Wählt die Samplezahl des Passes.
- **`pDepthStencilState`** = `&depthStencilState` – Aktiviert den Tiefentest.
- **`pColorBlendState`** = `&colorBlending / nullptr` – Der Schattenpass hat keine Farbausgabe.
- **`pDynamicState`** = `&dynamicState` – Deklariert die im Command Buffer veränderlichen Zustände.
- **`layout`** = `m_pipelineLayout / m_shadowLayout` – Verbindet die passenden Sets und Push Constants mit der Pipeline.
- **`renderPass`** = `m_renderPass / m_shadowPass` – Wählt die kompatible Passbeschreibung.
- **`subpass`** = `0` – Beide Pässe enthalten nur einen Subpass.
- **`basePipelineHandle`** = `VK_NULL_HANDLE` – Die Pipeline wird unabhängig erstellt.
- **`basePipelineIndex`** = `0` – Ohne Ableitung von einer Basispipeline bleibt der Index ungenutzt. Der Aufruf erstellt je eine Pipeline ohne Cache.

### Bilder, Sampler und Speicher

#### `VkBufferCreateInfo` · `vmaCreateBuffer`

- **`size`** = `size in Byte` – Reserviert die benötigte Datenmenge.
- **`usage`** = `VERTEX_BUFFER / INDEX_BUFFER / UNIFORM_BUFFER / STORAGE_BUFFER` – Die spätere Nutzung bestimmt die Pufferart. Staging verwendet TRANSFER_SRC, kopierte Ziele zusätzlich TRANSFER_DST.
- **`sharingMode`** = `EXCLUSIVE` – Eine Queue-Familie genügt.
- **`queueFamilyIndexCount`, `pQueueFamilyIndices`** = `0 / nullptr` – Exklusive Nutzung benötigt keine Liste von Queue-Familien.

#### `VkImageCreateInfo` · `vmaCreateImage`

- **`imageType`** = `2D` – Alle Texturen und Renderziele sind zweidimensional.
- **`format`** = `Textur- oder Zielformat / D32_SFLOAT` – Farben verwenden ihr jeweiliges Format, die Tiefenbilder 32-Bit-Fließkommazahlen.
- **`extent`** = `{width, height, 1}` – Die dritte Dimension hat bei 2D die Tiefe 1.
- **`mipLevels`, `arrayLayers`** = `1` – Nur Basisstufe und erste Ebene werden benötigt.
- **`samples`** = `8 / 1` – Die MSAA-Bilder verwenden acht Samples, Schattenkarte und Texturen eines.
- **`tiling`** = `OPTIMAL` – Die GPU darf die Speicheranordnung für ihre Zugriffe optimieren.
- **`usage`** = `COLOR_ATTACHMENT / DEPTH_STENCIL_ATTACHMENT` – Hauptfarbe und Tiefe sind Renderziele. Die Schattenkarte erhält zusätzlich SAMPLED.
- **`usage`** = `SAMPLED + TRANSFER_DST` – Materialtexturen erhalten Upload-Daten und werden danach gelesen.
- **`sharingMode`** = `EXCLUSIVE` – Eine Queue-Familie reicht aus.
- **`queueFamilyIndexCount`, `pQueueFamilyIndices`** = `0 / nullptr` – Bei exklusiver Nutzung entfällt die Familienliste.
- **`initialLayout`** = `UNDEFINED` – Vor dem ersten Schreiben gibt es keine zu erhaltenden Bilddaten.

#### `VmaAllocationCreateInfo` · `vmaCreateBuffer`, `vmaCreateImage`

- **`usage`** = `VMA_MEMORY_USAGE_AUTO` – VMA sucht einen passenden Speicherort.
- **`requiredFlags`** = `DEVICE_LOCAL / HOST_VISIBLE + HOST_COHERENT` – Statische Ressourcen liegen auf dem Gerät. Upload-, Frame- und Kachelpuffer sind direkt und kohärent beschreibbar.
- **`flags`** = `HOST_ACCESS_SEQUENTIAL_WRITE_BIT / 0` – Nur CPU-sichtbare Puffer werden fortlaufend beschrieben.
- **`minAlignment`** = `0` – Die Puffer benötigen keine zusätzliche Ausrichtung der Allokation.
- **`preferredFlags`, `memoryTypeBits`** = `0` – Es gibt keine weiteren Präferenzen oder Einschränkungen der Speichertypen.
- **`pool`, `pUserData`** = `nullptr` – Die Anwendung verwendet weder einen eigenen Speicherpool noch Zusatzdaten.
- **`priority`** = `0` – Es ist keine besondere Priorität vorgegeben. Der optionale Rückgabezeiger für Allokationsdetails bleibt leer, da das Handle genügt.

#### `VkImageViewCreateInfo` · `vkCreateImageView`

- **`image`** = `Handle des jeweiligen Bilds` – Wählt die Ressource der Ansicht.
- **`viewType`** = `2D` – Passt zu den Shadern und Framebuffer-Attachments.
- **`format`** = `Bildformat` – Die View interpretiert die Daten im ursprünglichen Format.
- **`components`** = `{}` – Die VkComponentMapping verwendet IDENTITY für alle vier Kanäle. Die Reihenfolge bleibt erhalten.
- **`subresourceRange`** = `{Aspekt, 0, 1, 0, 1}` – Beschränkt die Ansicht auf die einzige Stufe und Ebene.

#### `VkImageSubresourceRange` · `vkCreateImageView`, `vkCmdPipelineBarrier`

- **`aspectMask`** = `COLOR_BIT / DEPTH_BIT` – Wählt Farben für Texturen und Farbbilder oder Tiefe für Tiefenansichten.
- **`baseMipLevel`, `baseArrayLayer`** = `0` – Die Auswahl beginnt jeweils beim ersten Eintrag.
- **`levelCount`, `layerCount`** = `1` – a03 verwendet nur die Basisstufe einer Ebene.

#### `VkSamplerCreateInfo` für Materialien · `vkCreateSampler`

- **`magFilter`, `minFilter`** = `LINEAR` – Interpoliert Materialfarben beim Vergrößern und Verkleinern.
- **`mipmapMode`** = `LINEAR` – Bei einer Stufe hat die Interpolation zwischen Stufen keine Wirkung.
- **`addressModeU`, `addressModeV`, `addressModeW`** = `REPEAT` – Die Textur wiederholt sich außerhalb des UV-Bereichs. W bleibt bei 2D ungenutzt.
- **`mipLodBias`, `minLod`, `maxLod`** = `0` – Nur die Basisstufe wird gelesen.
- **`anisotropyEnable`** = `false` – Die Materialfilterung benötigt keine Anisotropie.
- **`maxAnisotropy`** = `1` – Bei deaktivierter Anisotropie ignoriert Vulkan den Wert.
- **`compareEnable`** = `false` – Der Shader liest Farben ohne Tiefenvergleich.
- **`compareOp`** = `ALWAYS` – Bei ausgeschaltetem Vergleich wirkungslos.
- **`borderColor`** = `INT_OPAQUE_BLACK` – Bei REPEAT wird keine Randfarbe abgerufen.
- **`unnormalizedCoordinates`** = `false` – Der Shader verwendet normierte UV-Koordinaten.

#### `VkSamplerCreateInfo` für Schatten · `vkCreateSampler`

- **`magFilter`, `minFilter`** = `NEAREST` – Jede PCF-Probe benötigt den einzelnen Tiefenwert.
- **`addressModeU`, `addressModeV`, `addressModeW`** = `CLAMP_TO_BORDER` – Proben außerhalb der Karte erhalten die Randfarbe. W ist bei 2D ohne Einfluss.
- **`borderColor`** = `FLOAT_OPAQUE_WHITE` – Der Rand liefert Tiefe 1 und vermeidet künstliche Schatten.
- **`mipmapMode`** = `NEAREST` – Der implizite Nullwert genügt bei nur einer Stufe.
- **`mipLodBias`, `minLod`, `maxLod`** = `0` – Die ausgelassenen Felder wählen die Basisstufe.
- **`anisotropyEnable`, `compareEnable`** = `false` – Der Shader vergleicht die Tiefen selbst und benötigt keine anisotrope Filterung.
- **`maxAnisotropy`, `compareOp`** = `0` – Bei deaktivierten Funktionen ignoriert Vulkan beide Felder.
- **`unnormalizedCoordinates`** = `false` – Die Abtastung erfolgt mit normierten Koordinaten.

### Befehle und eingebettete Werte

#### `VkRenderPassBeginInfo` · `vkCmdBeginRenderPass`

- **`renderPass`** = `m_renderPass / m_shadowPass` – Wählt die Passbeschreibung.
- **`framebuffer`** = `m_framebuffer / m_shadowFramebuffer` – Bindet die zum Pass passenden Bilder.
- **`renderArea`** = `{{0, 0}, extent}` – Der gesamte Zielbereich wird gezeichnet.
- **`clearValueCount`** = `2 / 1` – Der Hauptpass löscht Farbe und Tiefe, der Schattenpass nur Tiefe. Resolve benötigt keinen Löschwert.
- **`pClearValues`** = `clearValues.data() / &clear` – Die Reihenfolge folgt den Attachment-Indizes.

#### `VkClearValue` · `vkCmdBeginRenderPass`

- **`color`** = `clearDay / clearNight` – Für Farbe verwendet die Union den Zweig VkClearColorValue.
- **`color.float32`** = `{0.55, 0.75, 0.9, 1} / {0.003, 0.002, 0.002, 1}` – Der Himmel ist tagsüber hellblau und nachts fast schwarz. Alpha 1 macht ihn deckend.
- **`color.int32`, `color.uint32`** = `ungenutzt` – Die Ganzzahlvarianten der Union werden für diese Farbformate nicht gewählt.
- **`depthStencil`** = `{1, 0}` – Für Tiefe verwendet die Union den Zweig VkClearDepthStencilValue.
- **`depthStencil.depth`** = `1.0` – Der maximale Startwert lässt nähere Fragmente den LESS-Test bestehen.
- **`depthStencil.stencil`** = `0` – D32 hat keinen Stencil-Anteil.

#### `VkViewport` · `vkCmdSetViewport`

- **`x`, `y`** = `0` – Der Viewport beginnt am Bildursprung.
- **`width`, `height`** = `Breite und Höhe des Passes` – Die Projektion füllt das Ziel vollständig aus.
- **`minDepth`, `maxDepth`** = `0 / 1` – Die Abbildung nutzt den gesamten Vulkan-Tiefenbereich.

#### `VkRect2D` · `vkCmdSetScissor`, `vkCmdBeginRenderPass`

- **`offset`** = `{0, 0}` – VkOffset2D beginnt bei x und y gleich 0.
- **`extent`** = `{width, height}` – VkExtent2D deckt das ganze Bild ab. Im Schattenpass dient dieselbe Fläche als Renderbereich und Scissor.

#### `VkBufferCopy` · `vkCmdCopyBuffer`

- **`srcOffset`, `dstOffset`** = `0` – Beide ausgelassenen Versätze beginnen am jeweiligen Pufferanfang.
- **`size`** = `size in Byte` – Kopiert die vollständige Upload-Region.

#### `VkBufferImageCopy` · `vkCmdCopyBufferToImage`

- **`bufferOffset`** = `0` – Die Texturdaten beginnen beim ersten Byte.
- **`bufferRowLength`, `bufferImageHeight`** = `0` – Vulkan leitet die dicht gepackte Zeilen- und Bildanordnung aus imageExtent ab.
- **`imageSubresource`** = `{COLOR_BIT, 0, 0, 1}` – Wählt die einzige Texturebene über VkImageSubresourceLayers.
- **`imageOffset`** = `{0, 0, 0}` – Der VkOffset3D beginnt bei x, y und z gleich 0.
- **`imageExtent`** = `{width, height, 1}` – VkExtent3D umfasst die gesamte 2D-Textur mit Tiefe 1.

#### `VkImageSubresourceLayers` · `vkCmdCopyBufferToImage`

- **`aspectMask`** = `COLOR_BIT` – Der Upload überträgt Farbdaten.
- **`mipLevel`** = `0` – Die Kopie adressiert genau die Basisstufe.
- **`baseArrayLayer`** = `0` – Die erste Ebene ist das Ziel.
- **`layerCount`** = `1` – Die Textur hat nur eine Ebene.

#### `VkImageMemoryBarrier` · `vkCmdPipelineBarrier`

- **`image`** = `image` – Image::transitionLayout() ändert das Layout des hochgeladenen Bildes.
- **`subresourceRange`** = `subresourceRange` – Die Barriere betrifft die kopierte Farbebene.
- **`oldLayout`, `newLayout`** = `UNDEFINED → TRANSFER_DST_OPTIMAL` – Vor dem Upload wird das Bild zum Transferziel.
- **`srcAccessMask`, `dstAccessMask`** = `NONE → TRANSFER_WRITE` – Es gibt keine alten Daten. Die Phasen am Aufruf sind TOP_OF_PIPE → TRANSFER.
- **`oldLayout`, `newLayout`** = `TRANSFER_DST_OPTIMAL → SHADER_READ_ONLY_OPTIMAL` – Nach der Kopie soll der Fragmentshader die Textur lesen.
- **`srcAccessMask`, `dstAccessMask`** = `TRANSFER_WRITE → SHADER_READ` – Die Phasen TRANSFER → FRAGMENT_SHADER machen die geschriebenen Daten für die Abtastung sichtbar.
- **`srcQueueFamilyIndex`, `dstQueueFamilyIndex`** = `VK_QUEUE_FAMILY_IGNORED` – Das Bild wechselt nicht die Queue-Familie. Globale Speicher- und Pufferbarrieren entfallen, weil nur das Bild betroffen ist.

### Aufrufe ohne zusätzliche Struktur

`vkCmdBindPipeline`, `vkCmdBindVertexBuffers`, `vkCmdBindIndexBuffer` und `vkCmdBindDescriptorSets` verwenden bereits erzeugte Handles, Indizes und gegebenenfalls Offsets. Die Deskriptoren haben feste Bereiche, daher sind die Anzahl dynamischer Offsets 0 und der Zeiger leer. `vkCmdPushConstants` erhält die Anwendungsdaten direkt. `vkCmdSetDepthWriteEnable`, `vkCmdDrawIndexed` und `vkCmdEndRenderPass` benötigen ebenfalls keine eigene Info-Struktur.

Die Vulkan-Erzeugungs- und Freigabeaufrufe verwenden keine eigenen `VkAllocationCallbacks`. Der leere Zeiger überlässt Vulkan die Verwaltung seines Host-Speichers. VMA verwaltet separat die Speicherbelegung der Bilder und Puffer. `vmaMapMemory` und `vmaUnmapMemory` verwenden dafür direkt die Handles von Allocator und Allokation.
