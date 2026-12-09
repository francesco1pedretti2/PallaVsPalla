"""
SDK Python per creare palle di Palla VS Palla 3D senza AI.
Uso rapido:
  python tools/palla_sdk.py
Genera il codice pronto per il tasto "Importa palla" (oppure salva direttamente in palla_vs_palla_custom.txt).
"""
import os, subprocess, sys, time

class _RuleBuilder:
    def __init__(self, ball, trig, cond="1", interval="1.5", once=False):
        self._b, self._t, self._cond, self._int, self._once = ball, trig, str(cond), str(interval), once

    def _add(self, act, **kw):
        parts = [f"RULE: trig={self._t}", f"act={act}"]
        if self._cond != "1": parts.append(f'cond="{self._cond}"')
        if self._t == "EVERY": parts.append(f'int="{self._int}"')
        if self._once: parts.append('once="1"')
        for k, v in kw.items():
            if isinstance(v, bool): v = 1 if v else 0
            parts.append(f'{k}="{v}"')
        self._b.rules.append(" ".join(parts))
        return self._b

    def proiettili(self, danno=8, quantita=1, velocita=13, raggio=0.26, rimbalzi=0, insegue=False, trapassa=False, ang="angle"):
        return self._add("PROJ", amt=danno, cnt=quantita, spd=velocita, rad=raggio, bnc=rimbalzi, home=insegue, pierce=trapassa, ang=ang)
    def laser(self, danno=10, quantita=1, rimbalzi=2, ang="angle"):
        return self._add("LASER", amt=danno, cnt=quantita, bnc=rimbalzi, ang=ang)
    def raggio_ultra(self, danno=4, durata=2.5, rimbalzi=1, segue=True):
        return self._add("ULTRA_BEAM", amt=danno, dur=durata, bnc=rimbalzi, track=segue)
    def buco_nero(self, x="ex", y="ey", danno=4, durata=3.0, raggio=3.0, forza=12):
        return self._add("BLACK_HOLE", x=x, y=y, amt=danno, dur=durata, rad=raggio, spd=forza)
    def ferma_tempo(self, durata=2.0, scala=0.0, tutti=False):
        return self._add("TIME_SCALE", amt=scala, dur=durata, target="all" if tutti else "nearest")
    def muro(self, x="0", y="0", larghezza=3.5, altezza=0.8, durata=3.5, riflette=True):
        return self._add("WALL_BARRIER", x=x, y=y, w=larghezza, h=altezza, dur=durata, bnc=1 if riflette else 0)
    def gravita(self, gx=0, gy=9, durata=2.5, tutti=False):
        return self._add("GRAVITY_FLIP", x=gx, y=gy, dur=durata, target="all" if tutti else "nearest")
    def teletrasporto(self, x="0", y="0", dietro_nemico=True):
        return self._add("TELEPORT", x=x, y=y, target="behind" if dietro_nemico else "nearest")
    def esplosione(self, danno=15, raggio=3.2): return self._add("EXPLODE", amt=danno, rad=raggio)
    def onda(self, danno=11, raggio=4.0): return self._add("SHOCKWAVE", amt=danno, rad=raggio)
    def cloni(self, quantita=2, hp=28): return self._add("SPAWN_MINION", cnt=quantita, amt=hp)
    def torretta(self, danno=6, durata=6.0): return self._add("SPAWN_TURRET", amt=danno, dur=durata)
    def ruba_abilita(self): return self._add("STEAL_ABILITY")
    def cura(self, hp=12): return self._add("HEAL", amt=hp)
    def stordisci(self, durata=1.0): return self._add("STUN", dur=durata)
    def rallenta(self, durata=2.0): return self._add("SLOW", dur=durata)
    def veleno(self, danno=5, durata=4.0): return self._add("POISON", amt=danno, dur=durata)
    def scatto(self, velocita=18, ang="angle"): return self._add("DASH", spd=velocita, ang=ang)
    def distruggi_proiettili(self): return self._add("FREEZE_PROJ")

class Ball:
    def __init__(self, nome, rarita="EPICO", hp=135, dmg=8, velocita=1.0, taglia=1.15,
                 colore=(56, 189, 248), stile="none", regen=0, scudo=0, riflesso=0, rubavita=0, desc=""):
        self.nome = nome[:22]
        self.rarita = rarita.upper()
        self.hp = max(100, min(500, int(hp)))
        self.dmg = max(0, min(200, int(dmg)))
        self.velocita = velocita
        self.taglia = taglia
        self.colore = colore
        self.stile = stile
        self.regen, self.scudo, self.riflesso, self.rubavita = regen, scudo, riflesso, rubavita
        self.desc = desc or f"Palla {self.nome} creata con Python SDK"
        self.rules = []

    def all_inizio(self, once=True): return _RuleBuilder(self, "ON_START", once=once)
    def ogni(self, sec=2.0, cond="1"): return _RuleBuilder(self, "EVERY", cond=cond, interval=sec)
    def sul_muro(self, cond="1"): return _RuleBuilder(self, "ON_WALL", cond=cond)
    def al_colpo(self, cond="1"): return _RuleBuilder(self, "ON_HIT", cond=cond)
    def se_colpita(self, cond="1"): return _RuleBuilder(self, "ON_HURT", cond=cond)
    def se_uccide(self): return _RuleBuilder(self, "ON_KILL")
    def quando(self, cond="hppct<40", once=True): return _RuleBuilder(self, "WHEN", cond=cond, once=once)

    def to_script(self):
        r, g, b = self.colore
        lines = [
            "PALLA-VS-PALLA v1",
            f"CHAT: {self.desc}",
            f"NAME: {self.nome}",
            f"RARITY: {self.rarita}",
            f"HP: {self.hp}",
            f"DMG: {self.dmg}",
            f"SPEED: {self.velocita:.2f}",
            f"SIZE: {self.taglia:.2f}",
            f"COLOR: {r},{g},{b}",
            f"STYLE: {self.stile}",
        ]
        if self.regen > 0: lines.append(f"REGEN: {self.regen}")
        if self.scudo > 0: lines.append(f"SHIELD: {self.scudo}")
        if self.riflesso > 0: lines.append(f"REFLECT: {self.riflesso}")
        if self.rubavita > 0: lines.append(f"LIFESTEAL: {self.rubavita}")
        lines.extend(self.rules)
        return "\n".join(lines) + "\n"

    def copy_to_clipboard(self):
        txt = self.to_script()
        if sys.platform.startswith("win"):
            subprocess.run(["clip"], input=txt.encode("utf-8"), check=True)
        elif sys.platform == "darwin":
            subprocess.run(["pbcopy"], input=txt.encode("utf-8"), check=True)
        print("Copiato negli appunti! Ora premi 'Importa palla' dentro Palla VS Palla.")

if __name__ == "__main__":
    # Esempio: "Crono Vuoto"
    p = Ball("Crono Vuoto", rarita="ULTRA", hp=150, dmg=0, velocita=1.15, colore=(168, 85, 247), stile="orbit", scudo=60,
             desc="Apre buchi neri ogni 6s, ferma il tempo sotto il 40% HP e spara laser sui muri.")
    p.ogni(6.5).buco_nero(danno=4, durata=3.0, raggio=3.2, forza=13)
    p.quando("hppct<40", once=True).ferma_tempo(durata=2.2)
    p.sul_muro().laser(danno=9, quantita=2, rimbalzi=2)
    print(p.to_script())
    try:
        p.copy_to_clipboard()
    except Exception:
        pass