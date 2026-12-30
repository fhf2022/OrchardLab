// SPDX-License-Identifier: GPL-3.0-or-later
export interface PanelInfo {
  connected: boolean;
  frames: number;
  panelWidth: number;
  panelHeight: number;
  panelConnection: number;
  firstVariedFrame: number;
  displayError: number;
}
export const panelSurface: (id: string, attached: boolean) => number;
export const panelState: () => PanelInfo;
export const panelEvent: (kind: number, slot: number, phase: number, x: number, y: number, ns: number, connection: number) => number;
export const panelForeground: (visible: boolean) => number;
export const session: (action: number) => Promise<string>;
export const sessionStatus: () => string;
export const stop: () => void;
export const run: () => Promise<string>;
export const hello: (name: string) => Promise<string>;
export const sum: (left: string, right: string) => Promise<number>;
export const present: (surfaceId: string) => boolean;
export const release: (surfaceId: string) => void;
