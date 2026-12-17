// Browser.tsx — left 284px panel: Packs / Log / Files tabs — AGPL-3.0-or-later
//
// Packs and patches come from the native pack over the bridge; nothing in this
// pane is invented locally. With no host attached the app falls back to the
// mirror of the same catalogue in `data/demo.ts`, which is labelled by the
// status bar as having no bridge.

import { Search } from "lucide-react";
import { useState } from "react";
import type { PackSnapshot } from "selfsynth-ui-protocol";
import { Ingest, type IngestSourceView } from "./Ingest";
import { PackLogo } from "./PackLogo";

export interface BrowserProps {
  sessionIds: string[];
  pack: PackSnapshot;
  activePatchId: string;
  onSelectPatch: (id: string) => void;
  onProto: () => void;
  /** References dropped on the Ingest tab, with the host's verdict per row. */
  sources: IngestSourceView[];
  live: boolean;
  onIngestFiles: (files: File[]) => void;
  onRemoveSource: (id: string) => void;
}

type BrowserTab = "packs" | "log" | "files" | "ingest";

export function Browser({
  sessionIds,
  pack,
  activePatchId,
  onSelectPatch,
  onProto,
  sources,
  live,
  onIngestFiles,
  onRemoveSource,
}: BrowserProps) {
  const [tab, setTab] = useState<BrowserTab>("packs");
  const [query, setQuery] = useState("");
  const [selectedLibraryId, setSelectedLibraryId] = useState<string | null>(null);

  const libraries =
    pack.libraries && pack.libraries.length > 0
      ? pack.libraries
      : [{ id: pack.id, name: pack.name, count: pack.patches.length }];

  const needle = query.trim().toLowerCase();
  const filteredPatches = pack.patches.filter((patch) => {
    if (selectedLibraryId !== null) {
      // Map library id -> bank prefix(es)
      const bankPrefixMap: Record<string, string[]> = {
        "synth-80s": ["A", "B"],
        "yacht-rock-80s": ["Y"],
        "neo-soul": ["N"],
        "synth-70s": ["S7"],
        cinematic: ["C"],
        vibes: ["V"],
        house: ["H"],
        "synth-90s": ["S9"],
      };
      const prefixes = bankPrefixMap[selectedLibraryId];
      if (prefixes && !prefixes.some((p) => patch.bank.startsWith(p))) {
        return false;
      }
    }
    return (
      needle.length === 0 ||
      patch.name.toLowerCase().includes(needle) ||
      patch.bank.toLowerCase().includes(needle) ||
      patch.key.toLowerCase().includes(needle)
    );
  });

  return (
    <aside
      aria-label="Library browser"
      style={{
        display: "flex",
        flexDirection: "column",
        minHeight: 0,
        background: "var(--ss-surface)",
        border: "1px solid var(--ss-line)",
        borderRadius: "var(--ss-radius-lg)",
        overflow: "hidden",
      }}
    >
      <div
        role="tablist"
        aria-label="Browser sections"
        style={{
          display: "flex",
          gap: 2,
          padding: "6px var(--ss-space-2) 0",
          borderBottom: "1px solid var(--ss-line)",
          background: "var(--ss-surface)",
          flexShrink: 0,
        }}
      >
        {(["packs", "log", "files", "ingest"] as BrowserTab[]).map((entry) => (
          <TabButton
            key={entry}
            active={tab === entry}
            onClick={() => setTab(entry)}
            label={
              entry === "packs"
                ? "Packs"
                : entry === "log"
                  ? "Log"
                  : entry === "files"
                    ? "Files"
                    : "Ingest"
            }
          />
        ))}
      </div>

      <div
        style={{
          flex: 1,
          minHeight: 0,
          display: "flex",
          flexDirection: "column",
          gap: 10,
          padding: 10,
          overflowY: "auto",
        }}
      >
        {tab === "packs" && (
          <div style={{ display: "grid", gap: 10 }}>
            <label
              style={{
                display: "flex",
                alignItems: "center",
                gap: "var(--ss-space-2)",
                height: 30,
                padding: "0 10px",
                border: "1px solid var(--ss-line)",
                borderRadius: "var(--ss-radius-sm)",
                background: "var(--ss-surface-raised)",
              }}
            >
              <Search size={13} strokeWidth={1.5} color="var(--ss-faint)" />
              <input
                type="search"
                placeholder="Search patches"
                aria-label="Search patches"
                data-testid="search-input"
                value={query}
                onChange={(event) => setQuery(event.target.value)}
                style={{
                  flex: 1,
                  minWidth: 0,
                  border: 0,
                  outline: 0,
                  background: "transparent",
                  fontSize: "var(--ss-text-base)",
                }}
              />
            </label>

            <SectionHead label="Libraries" count={libraries.length} />
            <ul style={{ display: "flex", flexDirection: "column", gap: 2, margin: "0 -4px" }}>
              {libraries.map((lib) => {
                const isSelected = selectedLibraryId === lib.id;
                return (
                  <li key={lib.id}>
                    <button
                      type="button"
                      aria-pressed={isSelected}
                      onClick={() => setSelectedLibraryId(isSelected ? null : lib.id)}
                      style={{
                        display: "grid",
                        gridTemplateColumns: "auto 1fr auto",
                        alignItems: "center",
                        gap: "var(--ss-space-2)",
                        width: "100%",
                        height: 30,
                        padding: "0 var(--ss-space-2)",
                        border: 0,
                        borderLeft: `2px solid ${isSelected ? "var(--ss-accent)" : "transparent"}`,
                        borderRadius: "var(--ss-radius-sm)",
                        background: isSelected ? "var(--ss-accent-soft)" : "transparent",
                        color: isSelected ? "var(--ss-ink)" : "var(--ss-muted)",
                        fontSize: "var(--ss-text-base)",
                        textAlign: "left",
                        cursor: "pointer",
                      }}
                    >
                      <PackLogo packId={lib.id} size={16} />
                      <span>{lib.name}</span>
                      <span
                        style={{
                          fontFamily: "var(--ss-font-mono)",
                          fontSize: 9,
                          color: isSelected ? "var(--brand-gold-soft)" : "var(--ss-faint)",
                        }}
                      >
                        {lib.count}
                      </span>
                    </button>
                  </li>
                );
              })}
            </ul>

            <SectionHead label="Patches" count={filteredPatches.length} />
            <ul style={{ display: "flex", flexDirection: "column", gap: 1, margin: "0 -4px" }}>
              {filteredPatches.map((patch) => {
                const selected = patch.id === activePatchId;
                return (
                  <li key={patch.id} data-testid={`patch-${patch.id}`}>
                    <button
                      type="button"
                      aria-pressed={selected}
                      onClick={() => onSelectPatch(patch.id)}
                      style={{
                        display: "grid",
                        gridTemplateColumns: "44px 1fr 32px",
                        alignItems: "center",
                        gap: "var(--ss-space-2)",
                        width: "100%",
                        height: 30,
                        padding: "0 var(--ss-space-2)",
                        border: 0,
                        borderLeft: `2px solid ${selected ? "var(--ss-accent)" : "transparent"}`,
                        borderRadius: "var(--ss-radius-sm)",
                        background: selected ? "var(--ss-accent-soft)" : "transparent",
                        color: selected ? "var(--ss-ink)" : "var(--ss-muted)",
                        fontSize: "var(--ss-text-base)",
                        textAlign: "left",
                        cursor: "pointer",
                      }}
                    >
                      <span
                        style={{
                          fontFamily: "var(--ss-font-mono)",
                          fontSize: 9,
                          color: selected ? "var(--brand-gold-soft)" : "var(--ss-faint)",
                        }}
                      >
                        {patch.bank}
                      </span>
                      <span
                        style={{
                          fontWeight: 500,
                          whiteSpace: "nowrap",
                          overflow: "hidden",
                          textOverflow: "ellipsis",
                        }}
                      >
                        {patch.name}
                      </span>
                      <span
                        style={{
                          fontFamily: "var(--ss-font-mono)",
                          fontSize: 9,
                          color: "var(--ss-faint)",
                          textAlign: "right",
                        }}
                      >
                        {patch.bpm}
                      </span>
                    </button>
                  </li>
                );
              })}
            </ul>

            <p className="ss-note">
              {pack.name} {pack.version} · {pack.license}
            </p>

            <GhostFullBtn onClick={onProto}>Import pack…</GhostFullBtn>
          </div>
        )}

        {tab === "log" && (
          <div style={{ display: "grid", gap: 8 }}>
            <SectionHead label="Session log" count={sessionIds.length} />
            {sessionIds.length === 0 ? (
              <p className="ss-note">
                Nothing logged yet. The engine writes each progression to the session log as it
                plays, and keeps are flagged in place.
              </p>
            ) : (
              <ul style={{ display: "flex", flexDirection: "column", gap: "var(--ss-space-1)" }}>
                {sessionIds.map((id, index) => (
                  <li
                    key={id}
                    style={{
                      display: "grid",
                      gridTemplateColumns: "44px 1fr",
                      alignItems: "center",
                      gap: 6,
                      padding: "7px var(--ss-space-2)",
                      border: `1px solid ${index === 0 ? "var(--ss-accent)" : "var(--ss-line)"}`,
                      borderRadius: "var(--ss-radius-sm)",
                      background:
                        index === 0 ? "var(--ss-accent-soft)" : "var(--ss-surface-raised)",
                      fontSize: "var(--ss-text-sm)",
                    }}
                  >
                    <span
                      style={{
                        fontFamily: "var(--ss-font-mono)",
                        fontSize: 9,
                        color: "var(--ss-faint)",
                      }}
                    >
                      {id}
                    </span>
                    <span style={{ color: "var(--ss-muted)" }}>
                      {index === 0 ? "playing" : "logged progression"}
                    </span>
                  </li>
                ))}
              </ul>
            )}
            <GhostFullBtn onClick={onProto}>Export session…</GhostFullBtn>
          </div>
        )}

        {tab === "files" && (
          <div style={{ display: "grid", gap: 8 }}>
            <SectionHead label="Local files" count={2} />
            {[
              { name: "sessions.db", desc: "SQLite · app-private · written by the worker thread" },
              {
                name: "functional-harmony-v1",
                desc: "Built in · deterministic priors · no weights file",
              },
            ].map((file) => (
              <div
                key={file.name}
                style={{
                  display: "grid",
                  gap: 2,
                  padding: "8px var(--ss-space-2)",
                  border: "1px solid var(--ss-line)",
                  borderRadius: "var(--ss-radius-sm)",
                  background: "var(--ss-surface-raised)",
                }}
              >
                <span
                  style={{
                    fontFamily: "var(--ss-font-mono)",
                    fontSize: 9,
                    color: "var(--ss-ink)",
                    fontWeight: 500,
                  }}
                >
                  {file.name}
                </span>
                <span style={{ fontSize: "var(--ss-text-xs)", color: "var(--ss-faint)" }}>
                  {file.desc}
                </span>
              </div>
            ))}
            <p className="ss-note">
              Everything stays on this device. Export and port-in are explicit actions; nothing is
              uploaded.
            </p>
            <GhostFullBtn onClick={onProto}>Reveal folder…</GhostFullBtn>
          </div>
        )}

        {tab === "ingest" && (
          <Ingest
            sources={sources}
            live={live}
            onAdd={onIngestFiles}
            onRemove={onRemoveSource}
          />
        )}
      </div>
    </aside>
  );
}

// ─── Small helpers ────────────────────────────────────────────────────────────

function TabButton({
  active,
  onClick,
  label,
}: {
  active: boolean;
  onClick: () => void;
  label: string;
}) {
  return (
    <button
      type="button"
      role="tab"
      aria-selected={active}
      onClick={onClick}
      style={{
        height: 30,
        padding: "0 10px",
        border: 0,
        borderBottom: `2px solid ${active ? "var(--ss-accent)" : "transparent"}`,
        background: "transparent",
        color: active ? "var(--ss-ink)" : "var(--ss-muted)",
        fontSize: "var(--ss-text-xs)",
        fontWeight: 600,
        letterSpacing: "0.12em",
        textTransform: "uppercase",
        cursor: "pointer",
      }}
    >
      {label}
    </button>
  );
}

function SectionHead({ label, count }: { label: string; count: number }) {
  return (
    <div
      style={{
        display: "flex",
        alignItems: "center",
        justifyContent: "space-between",
        fontSize: 9,
        letterSpacing: "0.16em",
        color: "var(--ss-faint)",
        textTransform: "uppercase",
        paddingTop: 2,
      }}
    >
      <span>{label}</span>
      <span style={{ fontFamily: "var(--ss-font-mono)" }}>{count}</span>
    </div>
  );
}

function GhostFullBtn({
  children,
  onClick,
}: {
  children: React.ReactNode;
  onClick: () => void;
}) {
  return (
    <button
      type="button"
      onClick={onClick}
      style={{
        width: "100%",
        height: 30,
        padding: "0 var(--ss-space-3)",
        justifyContent: "center",
        display: "flex",
        alignItems: "center",
        gap: 7,
        border: "1px solid var(--ss-line)",
        borderRadius: "var(--ss-radius-sm)",
        background: "transparent",
        color: "var(--ss-muted)",
        fontSize: "var(--ss-text-sm)",
        fontWeight: 600,
        cursor: "pointer",
      }}
    >
      {children}
    </button>
  );
}
