// The scripts here use the shiki that tools/tig-syntax-filter has installed.
import { createRequire } from "node:module";
import { pathToFileURL } from "node:url";

/** The directory of the syntax filter, as a file URL. */
export const FILTER = new URL("../../../../tools/tig-syntax-filter/", import.meta.url);

const filter_require = createRequire(new URL("package.json", FILTER));

/**
 * @param id  A module specifier, e.g. "shiki/textmate".
 * @returns   The path of that module as tools/tig-syntax-filter resolves it.
 */
export function resolve_from_filter(id: string): string {
	return filter_require.resolve(id);
}

/**
 * @param id  A module specifier, e.g. "shiki/textmate".
 * @returns   That module's namespace, as tools/tig-syntax-filter would import it.
 */
export function import_from_filter(id: string): Promise<any> {
	return import(pathToFileURL(resolve_from_filter(id)).href);
}
