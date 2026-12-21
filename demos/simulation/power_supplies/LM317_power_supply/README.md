# Fonte LM317 / LM317 power supply

No Play interativo, T1 usa `builtin:transformer_1p_1s` com os valores originais
de `xformer.lib`: 50 H / 0,5 H, relação de espiras 10:1, resistências de 0,1 Ω /
1 Ω e acoplamento 1. Os terminais de mesma polaridade são 1 e 3; o pino 3 do
símbolo fica abaixo do pino 4. Os enrolamentos permanecem galvanicamente
separados. O modelo é linear, sem saturação ou perdas de núcleo.

Os demais modelos do fabricante e todos os campos SPICE tradicionais foram
preservados. Este circuito não utiliza interfaces externas; não deve pedir
permissão Host Bridge.

Interactive Play uses `builtin:transformer_1p_1s` for T1 with the original
`xformer.lib` values: 50 H / 0.5 H, 10:1 turns ratio, 0.1 Ω / 1 Ω winding
resistances and unity coupling. Like-polarity terminals are 1 and 3; symbol
pin 3 is drawn below pin 4. Windings are galvanically separate. This is a linear
model without saturation or core losses. Other manufacturer models and original
SPICE fields are preserved. No external interfaces are opened.
