# A03 – Beleuchtung und Schatten mit Vulkan

Der Einstieg liegt in [main.cpp](crat3r/src/a03/main.cpp). Die Shader stehen in [shaders/a03](crat3r/shaders/a03). Das CMake-Ziel `a03` übersetzt auch die Shader nach SPIR-V.

## Ablauf eines Bildes

`init` lädt die Szene und erzeugt die Ressourcen. Pro Bild aktualisiert die Oberfläche die Beleuchtung und die Szene berechnet die animierten Transformationen. Der Schattenpass ermittelt die nächstgelegenen Oberflächen aus Sicht der Sonne. Der Farbpass nutzt diese Tiefenwerte, die Kamera und die Materialdaten. Er zeichnet zuerst deckende Objekte und dann transparente Objekte von hinten nach vorne. Das Framework übernimmt die Ausgabe und die Synchronisation der gleichzeitig verarbeiteten Frames.

| Aufgabe | Umsetzung und Begründung |
|---|---|
| 3.1 | Position, UV und Normale liegen gemeinsam in einem Vertex. Location 2 liest die drei Normalenkomponenten über den Feldoffset. Die CPU bildet pro Objekt die invers transponierte 3×3-Teilmatrix, damit die Normale bei ungleichmäßiger Skalierung senkrecht bleibt. Zwei 4×4-Matrizen benötigen zusammen 128 Byte Push Constants. Der Fragmentshader normalisiert nach der Interpolation. Im ersten Commit bildet er die Normalen zur Kontrolle auf RGB von 0 bis 1 ab. |
| 3.2 | Die Kamera bestimmt die Blickrichtung. Das negative Vorzeichen der Sonnenrichtung liefert die Richtung zur Lichtquelle. Blinn-Phong kombiniert Umgebungslicht, den positiven Kosinus des Einfallswinkels und einen Glanzterm mit Exponent 100 für enge Reflexe. Diese Zwischenstufe ist im zweiten Commit enthalten. |
| 3.3 | Cook-Torrance ersetzt Blinn-Phong. GGX verteilt die Mikrofacetten, Smith mit Schlick-GGX modelliert ihre gegenseitige Abschattung und Schlick nähert die winkelabhängige Reflexion an. Die Grundreflexion geht mit zunehmendem Metallanteil von 0,04 zur Materialfarbe über. Die minimale Rauheit 0,045 begrenzt Spitzen bei ideal glatten Flächen. |
| 3.4 | `shadow.vert` benötigt nur Position und Sonnen-MVP. Die 2048×2048 große D32-Karte speichert nur deckende Flächen. Im Farbpass liefert die Division durch w die Lichtkoordinaten. Nur xy wird von −1…1 nach 0…1 umgerechnet, da Vulkan bereits Tiefen von 0 bis 1 verwendet. Ein winkelabhängiger Tiefenversatz reduziert Selbstverschattung. Außerhalb der Karte bleibt die Sonne sichtbar. |
| 3.5 | PCF vergleicht neun Tiefen in einem 3×3-Feld. Der Abstand entspricht einem Texel laut `textureSize`. Der Mittelwert der Vergleiche gewichtet nur das direkte Sonnenlicht. |
| 3.6 | Daytime verwendet die Sonne und keine Punktlichter. Nighttime aktiviert acht Punktlichter und senkt das Umgebungslicht. Für Abstand d unter Radius r gilt `(1 − (d/r)⁴)² / (1 + d²)`. Außerhalb entfällt der Beitrag. Jedes Licht verwendet dieselbe BRDF ohne Sonnenschatten. Die Farbe verwendet je acht Bits für Rot, Grün und Blau. |
| 3.7 | Farbe und Tiefe des Hauptpasses verwenden acht Samples pro Pixel. Der Subpass fasst die Farbwerte im einfach abgetasteten Ziel zusammen. Die GPU muss 8× MSAA für beide Formate unterstützen. Bei Größenänderungen entstehen Framebuffer, Bildressourcen und Kachelpuffer neu. |
| 3.8 | Die CPU zerlegt das Bild in 16×16 Pixel große Kacheln. Bei 1920×1080 entstehen 120×68 Masken mit je vier Byte. Die letzte Zeile deckt auch die übrigen acht Pixel ab. Der Shader wertet nur die gesetzten Bits aus. Mit **Tile light count** zeigt Blau keine und Rot alle aktiven Punktlichter an. |

### Wie die Lichtauswahl funktioniert

Die Zeilen der Kamera-Projektionsmatrix inklusive Ansicht liefern x, y und w im Clipraum. Für eine Spalte mit Grenzen a und b gelten die beiden Bedingungen `x − a·w ≥ 0` und `b·w − x ≥ 0`. Analog entstehen die Ebenen der Bildzeilen. Eine Lichtkugel entfällt, wenn ihr Mittelpunkt weiter als ihr Radius außerhalb einer Ebene liegt. Die Multiplikation des Radius mit der Länge der Ebenennormalen spart die Normierung.

Die Schnittmenge der Spalten- und Zeilenmaske ergibt die Kachelmaske. Der Test ist konservativ. An Ecken können zusätzliche Kandidaten bleiben, die der genaue Abstandstest im Shader verwirft. Die Sonne bleibt unabhängig von der Maske. Diese Variante braucht keinen Tiefenvorpass. Beim Vergleich der Nachtansicht mit allen acht Lichtern ergaben sich bei festem Animationsschritt in Frame 30 außerhalb der Oberfläche keine abweichenden Pixel.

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

| Funktion | Zeitpunkt und Grund |
|---|---|
| `vkDestroyShaderModule` | Nach der Pipeline-Erzeugung werden die einzelnen Module nicht mehr gebraucht. |
| `vkDestroyFramebuffer` | Gibt den Container vor seinen Bildansichten frei, auch bei Größenänderungen. |
| `vkDestroyImageView` | Entfernt die Ansicht vor dem zugehörigen Bild. |
| `vkDestroySampler` | Gibt die Filterzustände für Material und Schatten nach der letzten Nutzung frei. |
| `vkDestroyDescriptorPool` | Gibt alle aus diesem Pool reservierten Sets gemeinsam frei. |
| `vkDestroyDescriptorSetLayout` | Entfernt die Material- und Frame-Beschreibungen, sobald keine neuen Sets mehr benötigt werden. |
| `vkDestroyPipeline` | Gibt die beiden kompilierten Grafikpipelines nach der letzten Ausführung frei. |
| `vkDestroyPipelineLayout` | Gibt die jeweilige Schnittstelle für Sets und Push Constants frei. |
| `vkDestroyRenderPass` | Entfernt die Passbeschreibung nach dem zugehörigen Framebuffer und der Pipeline. |
