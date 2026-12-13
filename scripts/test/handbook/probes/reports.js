const host = get("#ct-reports:not([hidden])");
const count = selector => all(selector, host).length;
const changed = count(".cr-entry");
check(changed === (params.side ? 20 : 0), "Expected " + (params.side ? 20 : 0) + " differences, got " + changed);
if (params.side) {
  const column = "span[data-caption='" + params.side + "']";
  check(count(column + "[data-state=missing]") === 18 && count(column + "[data-state=outside]") === 2,
        "Expected 18 unregistered and two excluded tests on side " + params.side);
}
check(host.scrollWidth <= host.clientWidth + 1, "CTest comparison overflow");
const query = get("input[type=search]", host), mode = get("select", host);
change(mode, "all");
check(count(".cr-entry") === 299, "Lost CTest registrations");
change(query, "termin_window_manager_live", "input");
check(count(".cr-entry") === 1 && get(".cr-entry code", host).textContent === query.value, "Wrong CTest filter");
change(query, "", "input");
change(mode, "diff");
