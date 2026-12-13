const file = get("#tp-file"), source = get("#tp-source"), error = get("#tp-error");
const good = Uint8Array.from(atob(get("#tplt").samples[0].data), ch => ch.charCodeAt(0));
const broken = [good.slice(0, 0), good.slice(0, -1), new Uint8Array([...good, 0]), new Uint8Array(8 * 1024 * 1024 + 1)];
// Magic, envelope version, descriptor version, UTF-8, section count and string length.
for (const [position, value] of [[0, 2], [4, 4], [8, 6], [20, 255], [31, 2], [16, 250]]) {
  const bytes = good.slice();
  bytes[position] = value;
  broken.push(bytes);
}
for (const [i, bytes] of broken.entries()) {
  const files = new DataTransfer();
  files.items.add(new File([bytes], "Ошибка.pipeline-template"));
  file.files = files.files;
  file.dispatchEvent(new Event("change"));
  const limit = performance.now() + 3000;
  while (file.value && performance.now() < limit) await settle();
  check(!file.value && !error.hidden, "Invalid TPLT accepted or timed out: " + i);
  check(get("#tp-info").textContent.includes("Чужой маяк") && get("#tp-value").textContent === "Маяк",
        "Invalid TPLT replaced previous data: " + i);
}
change(source, 0);
check(error.hidden && source.length === 4, "Failed to return to built-in samples");
