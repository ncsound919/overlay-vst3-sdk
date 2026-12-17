import { useEffect, useRef, useState } from "react";
import { useBackendEvent } from "./hooks/useBackendEvent";

const FLOOR_DB = -60;
const RELEASE_DB_PER_S = 13;
const HOLD_S = 1.5;
const CLIP_HOLD_S = 2;

const clamp = (v: number, lo: number, hi: number) => Math.max(lo, Math.min(hi, v));
const toDb = (amplitude: number) => 20 * Math.log10(amplitude + 1e-6);
const dbToNorm = (db: number) => clamp((db - FLOOR_DB) / -FLOOR_DB, 0, 1);

interface MeterState {
  norm: number;
  peak: number;
  clip: boolean;
}

interface Physics {
  db: number;
  peakDb: number;
  holdUntil: number;
  peakUntil: number;
  clipUntil: number;
}

const MARKS: Array<[string, number]> = [
  ["0", 1],
  ["\u221212", 0.8],
  ["\u221224", 0.6],
  ["\u221248", 0.2],
];

// Protocol meter grammar: instant attack, ~13 dB/s release, 1.5 s hold, clip latch.
export function Meters({ layout = "vertical" }: { layout?: "vertical" | "rows" }) {
  const levels = useBackendEvent<number[]>("levels", [0, 0, 0, 0]);
  const channels = useBackendEvent<number>("channelCount", 2);
  const targets = useRef(levels);
  targets.current = levels;

  const [meters, setMeters] = useState<MeterState[]>(() =>
    Array.from({ length: 4 }, () => ({ norm: 0, peak: 0, clip: false })),
  );

  const physics = useRef<Physics[]>(
    Array.from({ length: 4 }, () => ({
      db: FLOOR_DB,
      peakDb: FLOOR_DB,
      holdUntil: 0,
      peakUntil: 0,
      clipUntil: 0,
    })),
  );

  useEffect(() => {
    let raf = 0;
    let last = performance.now();
    let lastRender = 0;

    const loop = (now: number) => {
      raf = requestAnimationFrame(loop);
      const dt = Math.min(0.1, (now - last) / 1000);
      last = now;
      const t = now / 1000;

      for (let i = 0; i < 4; i++) {
        const p = physics.current[i];
        const targetDb = clamp(toDb(targets.current[i] ?? 0), FLOOR_DB, 0);

        if (targetDb >= p.db) {
          p.db = targetDb;
          p.holdUntil = t + HOLD_S;
        } else if (t >= p.holdUntil) {
          p.db = Math.max(targetDb, p.db - RELEASE_DB_PER_S * dt);
        }

        if (targetDb >= p.peakDb) {
          p.peakDb = targetDb;
          p.peakUntil = t + HOLD_S;
        } else if (t >= p.peakUntil) {
          p.peakDb = Math.max(targetDb, p.peakDb - RELEASE_DB_PER_S * 2 * dt);
        }

        if (targetDb >= -0.1) p.clipUntil = t + CLIP_HOLD_S;
      }

      if (now - lastRender >= 33) {
        lastRender = now;
        setMeters(
          physics.current.map((p) => ({
            norm: dbToNorm(p.db),
            peak: dbToNorm(p.peakDb),
            clip: t < p.clipUntil,
          })),
        );
      }
    };

    raf = requestAnimationFrame(loop);
    return () => cancelAnimationFrame(raf);
  }, []);

  const stereo = channels > 1;
  const groups = [
    { label: "IN", indices: [0, 1] },
    { label: "OUT", indices: [2, 3] },
  ];

  if (layout === "rows") {
    const rows = groups.flatMap((group) =>
      group.indices
        .filter((i) => stereo || i % 2 === 0)
        .map((i) => {
          const m = meters[i];
          const db = m.norm * -FLOOR_DB + FLOOR_DB;
          return {
            key: i,
            dir: group.label === "IN" ? "in" : "out",
            id: `${group.label} ${i % 2 === 0 ? "L" : "R"}`,
            norm: m.norm,
            peak: m.peak,
            db,
          };
        }),
    );
    return (
      <div className="meter-rows">
        {rows.map((r) => (
          <div className={`meter-row ${r.dir}`} key={r.key}>
            <span className="mr-id">{r.id}</span>
            <div
              className="mr-track"
              role="meter"
              aria-label={`${r.id} level`}
              aria-valuemin={FLOOR_DB}
              aria-valuemax={0}
              aria-valuenow={Number(r.db.toFixed(1))}
              aria-valuetext={`${r.db.toFixed(1)} dB`}
            >
              <i style={{ width: `${r.norm * 100}%` }} />
              <em style={{ left: `${r.peak * 100}%` }} />
            </div>
            <span className="mr-val">{r.db.toFixed(1).replace("-", "\u2212")}</span>
          </div>
        ))}
        <div className="mr-scale" aria-hidden="true">
          <span>−48</span>
          <span>−24</span>
          <span>−12</span>
          <span>0</span>
        </div>
      </div>
    );
  }

  return (
    <div className="meters">
      {groups.map((group) => (
        <div className="meter-group" key={group.label}>
          <span className="meter-group-label">{group.label}</span>
          <div className="meter-pair">
            {group.indices.map((i) => {
              if (!stereo && i % 2 === 1) return null;
              const m = meters[i];
              const db = m.norm * -FLOOR_DB + FLOOR_DB;
              return (
                <div
                  key={i}
                  className="meter-bar"
                  role="meter"
                  aria-label={`${group.label} ${i % 2 === 0 ? "left" : "right"} level`}
                  aria-valuemin={FLOOR_DB}
                  aria-valuemax={0}
                  aria-valuenow={Number(db.toFixed(1))}
                  aria-valuetext={`${db.toFixed(1)} dB`}
                >
                  <div className="meter-fill" style={{ height: `${m.norm * 100}%` }} />
                  <div className="meter-peak" style={{ bottom: `${m.peak * 100}%` }} />
                  <span className={m.clip ? "meter-clip is-clipping" : "meter-clip"} />
                </div>
              );
            })}
          </div>
        </div>
      ))}
      <div className="meter-scale" aria-hidden="true">
        {MARKS.map(([label, pos]) => (
          <span key={label} style={{ bottom: `calc((100% - 10px) * ${pos} + 5px)` }}>
            {label}
          </span>
        ))}
      </div>
    </div>
  );
}
