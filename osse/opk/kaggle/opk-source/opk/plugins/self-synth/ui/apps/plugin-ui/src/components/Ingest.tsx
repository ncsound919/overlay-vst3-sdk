// Ingest.tsx — inspirations intake — AGPL-3.0-or-later
//
// This is the only surface where a reference enters the taste profile. A
// browser cannot hand the host a file path, so the bytes travel over the bridge
// as base64 and the worker decodes and analyses them. Nothing is uploaded, and
// nothing but features survives the analysis (SELF-SYNTH §4).
//
// The panel reports exactly what the host reports. A file the analyser cannot
// read says so; it never shows a success it did not receive.

import { FileUp, X } from "lucide-react";
import { useRef, useState } from "react";
import type { IngestKind, IngestStatus } from "selfsynth-ui-protocol";

export interface IngestSourceView {
  id: string;
  name: string;
  kind: IngestKind;
  bytes: number;
  status: IngestStatus | "queued";
  detail: string;
}

export interface IngestProps {
  sources: IngestSourceView[];
  live: boolean;
  onAdd: (files: File[]) => void;
  onRemove: (id: string) => void;
}

/** Formats the worker can decode today (JUCE basic formats). */
const AUDIO_EXTENSIONS = ["wav", "aif", "aiff", "flac", "ogg", "mp3"];

/** What a dropped file is, decided from its extension. */
export function classifyIngest(file: File): IngestKind {
  const extension = file.name.toLowerCase().split(".").pop() ?? "";
  if (AUDIO_EXTENSIONS.includes(extension)) {
    return "audio";
  }
  if (["mid", "midi", "smf"].includes(extension)) {
    return "midi";
  }
  if (["txt", "md", "json", "csv"].includes(extension)) {
    return "text";
  }
  if (["png", "jpg", "jpeg", "webp", "gif", "bmp"].includes(extension)) {
    return "image";
  }
  return "other";
}

const KIND_LABEL: Record<IngestKind, string> = {
  audio: "AUDIO",
  midi: "MIDI",
  text: "TEXT",
  image: "IMAGE",
  other: "FILE",
};

const STATUS_COLOUR: Record<IngestSourceView["status"], string> = {
  queued: "var(--ss-faint)",
  analysing: "var(--ss-live)",
  analysed: "var(--ss-success)",
  failed: "var(--ss-danger)",
  unsupported: "var(--ss-warning)",
};

function formatSize(bytes: number): string {
  if (bytes >= 1024 * 1024) {
    return `${(bytes / (1024 * 1024)).toFixed(1)} MB`;
  }
  return `${Math.max(1, Math.round(bytes / 1024))} KB`;
}

export function Ingest({ sources, live, onAdd, onRemove }: IngestProps) {
  const inputRef = useRef<HTMLInputElement>(null);
  const [dragging, setDragging] = useState(false);

  const openPicker = () => inputRef.current?.click();

  return (
    <div style={{ display: "grid", gap: 10 }} data-testid="ingest-panel">
      <div
        role="button"
        tabIndex={0}
        aria-label="Add reference audio"
        data-testid="ingest-dropzone"
        onClick={openPicker}
        onKeyDown={(event) => {
          if (event.key === "Enter" || event.key === " ") {
            event.preventDefault();
            openPicker();
          }
        }}
        onDragOver={(event) => {
          event.preventDefault();
          setDragging(true);
        }}
        onDragLeave={() => setDragging(false)}
        onDrop={(event) => {
          event.preventDefault();
          setDragging(false);
          onAdd(Array.from(event.dataTransfer.files));
        }}
        style={{
          display: "grid",
          justifyContent: "center",
          justifyItems: "center",
          gap: 6,
          padding: "18px 10px",
          border: `1px dashed ${dragging ? "var(--ss-accent)" : "var(--ss-line-strong)"}`,
          borderRadius: "var(--ss-radius-md)",
          background: dragging ? "var(--ss-accent-soft)" : "var(--ss-surface-raised)",
          cursor: "pointer",
          textAlign: "center",
        }}
      >
        <FileUp
          size={18}
          strokeWidth={1.5}
          color={dragging ? "var(--ss-accent)" : "var(--ss-muted)"}
        />
        <span style={{ fontSize: "var(--ss-text-sm)", fontWeight: 600, color: "var(--ss-ink)" }}>
          Drop audio here
        </span>
        <span style={{ fontSize: "var(--ss-text-xs)", color: "var(--ss-muted)" }}>
          or click to choose files
        </span>
      </div>

      <input
        ref={inputRef}
        type="file"
        multiple
        accept=".wav,.aif,.aiff,.flac,.ogg,.mp3,audio/*"
        data-testid="ingest-input"
        onChange={(event) => {
          const files = Array.from(event.target.files ?? []);
          event.target.value = "";
          onAdd(files);
        }}
        style={{ display: "none" }}
      />

      <p className="ss-note" style={{ margin: 0 }}>
        WAV · AIFF · FLAC · OGG · MP3. Analysed on this machine; the audio is dropped after
        analysis and only feature statistics stay in the profile.
      </p>

      {!live && (
        <p className="ss-note" style={{ margin: 0, color: "var(--ss-warning)" }}>
          No host attached — files are listed but cannot be analysed until the plugin is open in a
          DAW.
        </p>
      )}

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
        <span>References</span>
        <span style={{ fontFamily: "var(--ss-font-mono)" }}>{sources.length}</span>
      </div>

      {sources.length === 0 ? (
        <p className="ss-note" style={{ margin: 0 }}>
          Nothing ingested yet. Drop a track you own and the profile moves towards it — the session
          keeps its own mood on top.
        </p>
      ) : (
        <ul style={{ display: "flex", flexDirection: "column", gap: 4 }}>
          {sources.map((source) => (
            <li
              key={source.id}
              data-testid={`ingest-row-${source.id}`}
              style={{
                display: "grid",
                gridTemplateColumns: "1fr auto",
                gap: "2px 8px",
                padding: "7px var(--ss-space-2)",
                border: "1px solid var(--ss-line)",
                borderRadius: "var(--ss-radius-sm)",
                background: "var(--ss-surface-raised)",
              }}
            >
              <span
                style={{
                  minWidth: 0,
                  overflow: "hidden",
                  textOverflow: "ellipsis",
                  whiteSpace: "nowrap",
                  fontSize: "var(--ss-text-sm)",
                  color: "var(--ss-ink)",
                }}
                title={source.name}
              >
                {source.name}
              </span>
              <button
                type="button"
                aria-label={`Remove ${source.name}`}
                onClick={() => onRemove(source.id)}
                style={{
                  border: 0,
                  background: "transparent",
                  color: "var(--ss-faint)",
                  cursor: "pointer",
                  padding: 0,
                  lineHeight: 1,
                }}
              >
                <X size={12} strokeWidth={1.5} />
              </button>

              <span
                style={{
                  gridColumn: "1 / -1",
                  display: "flex",
                  alignItems: "center",
                  gap: 6,
                  fontFamily: "var(--ss-font-mono)",
                  fontSize: 9,
                  color: "var(--ss-faint)",
                }}
              >
                <span style={{ color: "var(--ss-muted)" }}>{KIND_LABEL[source.kind]}</span>
                <span aria-hidden>·</span>
                <span>{formatSize(source.bytes)}</span>
                <span aria-hidden>·</span>
                <span style={{ color: STATUS_COLOUR[source.status], textTransform: "uppercase" }}>
                  {source.status}
                </span>
              </span>

              {source.detail.length > 0 && (
                <span
                  style={{
                    gridColumn: "1 / -1",
                    fontSize: "var(--ss-text-xs)",
                    color:
                      source.status === "failed" || source.status === "unsupported"
                        ? "var(--ss-muted)"
                        : "var(--ss-faint)",
                  }}
                >
                  {source.detail}
                </span>
              )}
            </li>
          ))}
        </ul>
      )}
    </div>
  );
}
