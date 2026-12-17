// Self-Synth design package — AGPL-3.0-or-later
//
// Shared across shells: tokens.css holds the theming contract (imported by every
// app), tokens.ts mirrors the numeric scale for code that needs values.
//
// Components live with their consumer (`apps/plugin-ui/src/components`) until
// the Android shell needs them too; this package deliberately exports only the
// token layer so it can never drift from what is actually implemented.

export * from "./tokens";
