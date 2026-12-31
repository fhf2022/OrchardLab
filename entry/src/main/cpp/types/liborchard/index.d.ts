// SPDX-License-Identifier: GPL-3.0-or-later
export interface PanelInfo {
  connected: boolean;
  frames: number;
  panelWidth: number;
  panelHeight: number;
  panelConnection: number;
  firstVariedFrame: number;
  firstScreenFrame: number;
  displayError: number;
  appFault: number;
}
export const panelSurface: (id: string, attached: boolean) => number;
export const radioStatus: (first: number, second: number) => void;
export const wifiStatus: (state: number, rssi: number, frequency: number, speed: number, address: number,
  mask: number, gateway: number, level: number) => void;
export const phoneStatus: (zone: string, percent: number, state: number, plug: number, present: number,
  temperature: number, millivolts: number, milliamps: number) => void;
export const panelState: () => PanelInfo;
export const panelEvent: (kind: number, slot: number, phase: number, x: number, y: number, ns: number, connection: number) => number;
export const panelForeground: (visible: boolean) => number;
export const session: (action: number) => Promise<string>;
export const sessionStatus: () => string;
export const importIpa: (fd: number) => Promise<string>;
export const ipaStatus: () => string;
export const shareFiles: (action: number, fd: number, argument: string) => Promise<string>;
export const graphicsAvailable: () => boolean;
export const stop: () => void;
export const run: () => Promise<string>;
export const hello: (name: string) => Promise<string>;
export const sum: (left: string, right: string) => Promise<number>;
export const present: (surfaceId: string) => boolean;
export const release: (surfaceId: string) => void;
