export const run: () => Promise<string>;
export const hello: (name: string) => Promise<string>;
export const sum: (left: string, right: string) => Promise<number>;
export const present: (surfaceId: string) => boolean;
export const release: (surfaceId: string) => void;
