#!/usr/bin/env python3
"""Gera viewer.ico (16, 32 e 48 px) desenhado por código, sem bibliotecas de fora.

Desenho: quadrado arredondado verde #22C55E com um monitor branco estilizado (tela com borda, pé e base).
Cada tamanho é desenhado com 8 x 8 amostras por pixel (bordas suaves) e gravado como BMP de 32 bits (BGRA) dentro
do .ico, com a máscara AND exigida pelo formato.

Uso: python3 gerar_icone.py            (grava viewer.ico na pasta deste script)
"""
import os
import struct

VERDE = (0x22, 0xC5, 0x5E)
BRANCO = (0xFF, 0xFF, 0xFF)
AMOSTRAS = 8


def dentro_arredondado(x, y, x0, y0, x1, y1, r):
    """1 se (x, y) está dentro do retângulo [x0, x1) x [y0, y1) de cantos com raio r (unidades de 0 a 1)."""
    if x < x0 or x >= x1 or y < y0 or y >= y1:
        return False
    cx = min(max(x, x0 + r), x1 - r)
    cy = min(max(y, y0 + r), y1 - r)
    return (x - cx) ** 2 + (y - cy) ** 2 <= r * r


def cor_em(x, y):
    """Cor (r, g, b, a) do desenho no ponto (x, y) em [0, 1)."""
    if not dentro_arredondado(x, y, 0.03, 0.03, 0.97, 0.97, 0.20):
        return (0, 0, 0, 0)
    # Tela: retângulo branco com o "vidro" verde dentro (borda branca grossa o bastante para 16 px).
    if dentro_arredondado(x, y, 0.17, 0.20, 0.83, 0.64, 0.06):
        if dentro_arredondado(x, y, 0.255, 0.285, 0.745, 0.555, 0.02):
            return VERDE + (255,)
        return BRANCO + (255,)
    # Pé e base.
    if 0.445 <= x < 0.555 and 0.64 <= y < 0.74:
        return BRANCO + (255,)
    if dentro_arredondado(x, y, 0.30, 0.72, 0.70, 0.80, 0.03):
        return BRANCO + (255,)
    return VERDE + (255,)


def desenhar(n):
    """Pixels BGRA de baixo para cima (como o BMP pede)."""
    linhas = []
    for py in range(n):
        linha = bytearray()
        for px in range(n):
            soma = [0, 0, 0, 0]
            for sy in range(AMOSTRAS):
                for sx in range(AMOSTRAS):
                    r, g, b, a = cor_em((px + (sx + 0.5) / AMOSTRAS) / n, (py + (sy + 0.5) / AMOSTRAS) / n)
                    soma[0] += r * a
                    soma[1] += g * a
                    soma[2] += b * a
                    soma[3] += a
            total = AMOSTRAS * AMOSTRAS
            alfa = soma[3] / total
            if soma[3]:
                r, g, b = (round(soma[i] / soma[3]) for i in range(3))
            else:
                r = g = b = 0
            linha += bytes((b, g, r, round(alfa)))
        linhas.append(bytes(linha))
    return b"".join(reversed(linhas))


def entrada_bmp(n):
    pixels = desenhar(n)
    cabecalho = struct.pack("<IiiHHIIiiII", 40, n, n * 2, 1, 32, 0, len(pixels), 0, 0, 0, 0)
    # Máscara AND: 1 bit por pixel, linhas alinhadas em 4 bytes; 0 = usa o alfa (tudo zero).
    mascara = bytes(((n + 31) // 32) * 4 * n)
    return cabecalho + pixels + mascara


def main():
    tamanhos = (16, 32, 48)
    imagens = [entrada_bmp(n) for n in tamanhos]
    saida = bytearray(struct.pack("<HHH", 0, 1, len(tamanhos)))
    deslocamento = 6 + 16 * len(tamanhos)
    for n, img in zip(tamanhos, imagens):
        saida += struct.pack("<BBBBHHII", n, n, 0, 0, 1, 32, len(img), deslocamento)
        deslocamento += len(img)
    for img in imagens:
        saida += img
    caminho = os.path.join(os.path.dirname(os.path.abspath(__file__)), "viewer.ico")
    with open(caminho, "wb") as f:
        f.write(saida)
    print(f"{caminho}: {len(saida)} bytes")


if __name__ == "__main__":
    main()
