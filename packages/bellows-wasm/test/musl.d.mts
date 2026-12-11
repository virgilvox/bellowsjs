/** Run fn (sync or async) with Math's transcendentals swapped for the module's musl; restored after. */
export function withMusl<T>(fn: () => T | Promise<T>): Promise<T>;
