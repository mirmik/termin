export const TERMIN_WEB_ASSET_REVISION = "20261215-target";

export function webAssetUrl(file, relativePath = file) {
    const embedded = globalThis.document?.getElementById(`termin-web-asset-${file}`);
    return embedded?.href ?? new URL(`${relativePath}?v=${TERMIN_WEB_ASSET_REVISION}`, import.meta.url).href;
}
