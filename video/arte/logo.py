"""Logotipo do evento fictício da demonstração (Arraiá da Praça): bandeirinhas e fogueira, em preto e branco
para sair bem na impressora térmica. Gera logo-arraia.png (o que vai na ficha)."""
import math
import sys
from pathlib import Path

from PIL import Image, ImageDraw

L, A = 1200, 860
img = Image.new("L", (L, A), 255)
d = ImageDraw.Draw(img)


def curva(x):
    # Varal das bandeirinhas: uma barriga suave entre as duas pontas
    return 70 + 120 * (1 - ((x - L / 2) / (L / 2 - 30)) ** 2)


d.line([(x, curva(x)) for x in range(30, L - 29, 4)], fill=0, width=10)
n = 9
for i in range(n):
    cx = 30 + (L - 60) * (i + 0.5) / n
    y = curva(cx)
    w, h = 92, 150
    topo = [(cx - w / 2, y), (cx + w / 2, y)]
    corpo = topo + [(cx + w / 2, y + h), (cx, y + h - 46), (cx - w / 2, y + h)]
    if i % 2 == 0:
        d.polygon(corpo, fill=0)
    else:
        d.polygon(corpo, fill=255, outline=0)
        d.line(corpo + [corpo[0]], fill=0, width=10)
        d.ellipse([cx - 16, y + 40, cx + 16, y + 72], fill=0)

# Fogueira: lenha cruzada e a chama
base = A - 40
cx = L / 2


def tora(angulo, comprimento=440, grossura=64):
    a = math.radians(angulo)
    dx, dy = math.cos(a) * comprimento / 2, math.sin(a) * comprimento / 2
    nx, ny = -math.sin(a) * grossura / 2, math.cos(a) * grossura / 2
    c = (cx, base - 50)
    pts = [(c[0] - dx + nx, c[1] - dy + ny), (c[0] + dx + nx, c[1] + dy + ny),
           (c[0] + dx - nx, c[1] + dy - ny), (c[0] - dx - nx, c[1] - dy - ny)]
    d.polygon(pts, fill=0)
    for s in (-1, 1):
        ex, ey = c[0] + s * dx, c[1] + s * dy
        d.ellipse([ex - grossura / 2, ey - grossura / 2, ex + grossura / 2, ey + grossura / 2], fill=0)
        d.ellipse([ex - 15, ey - 15, ex + 15, ey + 15], fill=255)


def bezier(p0, p1, p2, p3, passos=60):
    pts = []
    for k in range(passos + 1):
        t = k / passos
        u = 1 - t
        pts.append((u ** 3 * p0[0] + 3 * u * u * t * p1[0] + 3 * u * t * t * p2[0] + t ** 3 * p3[0],
                    u ** 3 * p0[1] + 3 * u * u * t * p1[1] + 3 * u * t * t * p2[1] + t ** 3 * p3[1]))
    return pts


def chama(cx, by, w, h, cor):
    ponta = (cx + 0.10 * w, by - h)
    direita = bezier((cx, by), (cx + 0.62 * w, by), (cx + 0.52 * w, by - 0.58 * h), ponta)
    esquerda = bezier(ponta, (cx - 0.12 * w, by - 0.62 * h), (cx - 0.66 * w, by - 0.30 * h), (cx, by))
    d.polygon(direita + esquerda, fill=cor)


chama(cx, base - 80, 300, 380, 0)
chama(cx + 6, base - 104, 150, 220, 255)
chama(cx + 8, base - 118, 62, 104, 0)
tora(-15)
tora(15)

img = img.point(lambda v: 0 if v < 128 else 255).convert("1")
destino = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).with_name("logo-arraia.png")
img.save(destino)
print(destino)
