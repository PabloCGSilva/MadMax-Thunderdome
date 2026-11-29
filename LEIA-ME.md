# Mad Max – Thunderdome (v0.9.2-beta3)

O Mad Max foi lançado com uma arena de luta que o jogador nunca consegue
alcançar: um domo com jaula na beira do The Big Nothing, com arquibancadas,
portão, anfitrião (o Crow Dazzle) e gerador de ondas de inimigos, desligado
antes do lançamento. Este mod liga a arena de novo e a transforma numa luta
completa.

**Esta é uma versão beta.** Faça backup dos seus saves antes de testar.

**Download:** os pacotes prontos para instalar (plugin + arquivos de dados)
estão na página de [Releases](https://github.com/PabloCGSilva/MadMax-Thunderdome/releases):
um para a **GOG** e um para a **Steam**. Pegue o da sua cópia do jogo.
Este repositório tem o código-fonte do plugin.

## Novidades da 0.9.2-beta3

* **Funciona na Steam, testado na Steam.** O plugin acha todas as funções do
  jogo de que precisa na versão da Steam (`MadMax.exe`), e o pacote da Steam
  traz os arquivos da arena feitos com os dados da própria versão da Steam.
* **Os snipers voltaram.** Desde que o acampamento entrou, o jogo cancelava
  os snipers no começo das ondas 3 e 5 para abrir vaga para os inimigos da
  onda. Agora eles aparecem de novo na plataforma de entrada.
* **A onda não espera mais pelo sniper.** A arena contava um sniper ainda na
  plataforma como inimigo da onda, e a próxima onda nunca vinha. Os snipers
  não contam mais.

## O que tem

* **A arena no mapa.** Uma bandeira *Pit Fight* marca o lugar desde o
  começo, e ela é um ponto de viagem rápida chamado *Thunderdome*. Também dá
  para ir dirigindo.
* **Seis ondas** de War Boys e Roadkills. Uns pulam da beira das
  arquibancadas, outros entram pelo portão da jaula: defensores com escudo,
  gimps e dois **Top Dogs** na última onda. O portão fica fechado enquanto
  você luta.
* **A Tenderloin** como adversária final. Alguns segundos depois da última
  onda ela entra na jaula. Derrube ela para vencer.
* **Torcida.** Uns 200 espectadores torcem no domo e nas arquibancadas.
* **Um acampamento em volta da arena.** Guardas com bestas na plataforma de
  entrada, trabalhadores, civis e NPCs sentados, além de snipers atirando na
  jaula.
* **Um War Crier** que fortalece os inimigos enquanto o medidor está cheio, e
  **Thunder Sticks** num suporte, também carregados por alguns gimps.
* **Para começar a luta,** fale com Crow Dazzle. Você é levado para dentro da
  jaula, onde as ondas começam. No fim da luta você é levado para fora.

## Instalação

1. Copie tudo do pacote da sua loja para a pasta do Mad Max (a que tem o
   `AVAMain.exe` na GOG, ou o `MadMax.exe` na Steam), juntando as pastas
   `scripts` e `dropzone`. Ao atualizar, substitua os arquivos antigos.
2. O `dinput8.dll` é o Ultimate ASI Loader. Se você já tem de outro mod,
   fique com o seu.
3. Abra o jogo. O `scripts\Thunderdome.log` mostra o que o plugin encontrou.

Para desinstalar, apague o `scripts\Thunderdome.asi` e os arquivos que este
pacote colocou no `dropzone`.

## Por que tem um plugin

Quase tudo são dados do jogo no `dropzone`. O plugin pequeno faz o que os
dados não conseguem:

* Os inimigos que entram pelo portão são dos Roadkills, e o jogo só carrega
  os modelos deles perto do território deles. O plugin carrega esses
  modelos quando a arena começa. Sem ele a luta para na onda 2.
* O save guarda se cada ponto de viagem rápida está ligado. Depois de
  carregar qualquer save, o plugin liga de novo o ponto do Thunderdome.
* Carregar um save também descarrega esses modelos de inimigos, então o plugin
  carrega de novo.
* Os NPCs da arena contariam como lutadores e impediriam o fim da onda. O
  plugin tira os personagens não hostis dessa contagem.
* O War Crier precisa de ajuda para funcionar na arena, que não é um
  acampamento de verdade.
* Arquivos na dropzone substituem efeitos que o jogo tem na memória, mesmo com
  um deles tocando. À noite isso derrubava o jogo na viagem rápida para a
  arena, por causa do efeito da respiração fria. O plugin mantém o efeito na
  memória.

## Requisitos e compatibilidade

* Testado na **GOG** e na **Steam**. Cada loja tem o seu pacote: os
  arquivos da arena são diferentes nas duas versões do jogo, e os da GOG
  substituiriam efeitos e animações que a versão da Steam já está usando.
  Não misture os dois.
* Na Steam o plugin espera o DRM do jogo terminar antes de procurar as funções
  do jogo (alguns segundos depois de abrir). Se não achar, ele avisa no log; a
  arena carrega mesmo assim, mas a luta pode parar na onda 2.
* Ele substitui, pelo dropzone: `locations/world.bin` (duas entradas da
  arena ligadas), os arquivos da arena em
  `locations/a01/activities/thunderdome/`, `global/global.blo`,
  `global/mapicons.mapiconsc`, `missions/restartpoints.restartpointsc`,
  `gui/map.guixc` e os dez `text/master_gui_*.stringlookup`. Outro mod que
  substitua algum desses arquivos não funciona junto com este. Por exemplo,
  mods que mexem no `world.bin`, como o *Respawning Scrapulances*.
* Funciona junto com Enhanced Convoys, Wasteland Storms e Enhanced
  Archangels.

## Problemas conhecidos

* **Paredes invisíveis dentro da jaula.** Alguns pontos do piso da jaula
  bloqueiam a passagem, provavelmente onde ficavam marcadores de spawn
  originais. Em investigação.
* Uma tempestade de areia chegando na arena já travou o jogo por alguns
  segundos, e depois ele voltou.
* Numa tempestade, raios atingiram os NPCs da arena e o jogador foi levado
  para fora do domo com a Tenderloin ainda viva. Voltar pelo teto permitiu
  terminar a luta.
* Não testado ainda: lutar uma segunda vez na mesma sessão, e carregar um
  save feito dentro da arena durante a luta.

## O que relatar

Mande o `scripts\Thunderdome.log` (e o `Thunderdome.previous.log` se você
reiniciou o jogo), dizendo:

* a versão do jogo (GOG ou Steam),
* até onde a luta foi (número da onda, Top Dogs, Tenderloin),
* qualquer coisa que ficou parada, caiu pelo chão ou nunca apareceu.

## Compilar o plugin

Visual Studio 2022 (v143), x64 Release:

```
MSBuild Thunderdome.vcxproj /p:Configuration=Release /p:Platform=x64
```

O resultado é o `bin\Thunderdome.asi`. O `tools/gen_sigs.py` gera de novo as
assinaturas a partir de um `AVAMain.exe` da GOG (precisa de `pefile` e
`capstone`). A forma da Steam de cada assinatura está em `g_steamPatterns`, no
`thunderdome.cpp`.

## Agradecimentos

* **liber88**, que deu ao autor uma cópia do jogo na Steam, para a versão da
  Steam poder ser testada diretamente.
* **Rick Gibbed** pelas ferramentas Gibbed do Mad Max, e **gigaHours** pelo
  fork com que elas foram feitas.
* **Tsuda Kageyu** pelo MinHook, **ThirteenAG** pelo Ultimate ASI Loader.
* **Avalanche Studios** pelo Mad Max, e por ter deixado o Thunderdome nos
  arquivos do jogo.

## Licença

MIT para o código do plugin (`thunderdome.cpp`, `tools/`), veja o `LICENSE`.
O MinHook incluído mantém a licença dele. Os arquivos de dados do pacote são
cópias modificadas dos arquivos do próprio jogo, veja o
`THIRD-PARTY-NOTICES.md`.
