// Enhance the Markdown example on the hosted power-saving guide.
(() => {
  const root = document.getElementById("esp32-energy");
  if (!root) return;

  // Use the unrounded chip currents from the guide. An edited current
  // replaces the model for this window until a new clock is selected.
  const currents = {5: 13.575, 8: 13.8, 10: 13.95, 20: 14.7,
                    40: 16.2, 80: 28.4, 160: 39.9, 240: 51.2};
  root.innerHTML = `
    <form aria-label="ESP32-S3 energy calculator">
      <div class="energy-heading">
        <strong>Estimate one window at 3.3 V</strong>
        <button type="reset">Reset example</button>
      </div>
      <p>The example uses 35 packets received and 8 replies at 80 MHz with a
         512 ms polling cap. Changing MHz updates awake current. Enter the
         timing for that speed. Set other loads to zero for the chip alone.</p>
      <div class="energy-inputs">
        <label>Actual clock (MHz)<select name="clock"></select></label>
        <label>Elapsed time (s)<input name="elapsed" type="number" step="any" min="0" required value="60.368"></label>
        <label>Awake time (s)<input name="awake" type="number" step="any" min="0" required value="11.021"></label>
        <label>Awake current (mA)<input name="active" type="number" step="any" min="0" required value="28.4"></label>
        <label>Sleep current (mA)<input name="sleep" type="number" step="any" min="0" required value="0.24"></label>
        <label>Other loads, average (mW)<input name="other" type="number" step="any" min="0" required value="33"></label>
      </div>
      <div role="status" aria-atomic="true">
        <div class="energy-error"></div>
        <div class="energy-results">
          <div class="energy-values">
            <span>Window energy<strong></strong></span>
            <span>Average power<strong></strong></span>
            <span>If repeated all day<strong></strong></span>
          </div>
          <div class="energy-bar" aria-hidden="true"><i></i><i></i><i></i></div>
          <div class="energy-legend"><span></span><span></span><span></span></div>
        </div>
      </div>
    </form>`;

  const form = root.querySelector("form");
  const fields = form.elements;
  for (const mhz of Object.keys(currents)) {
    fields.clock.add(new Option(mhz, mhz, mhz === "80", mhz === "80"));
  }
  const error = root.querySelector(".energy-error");
  const results = root.querySelector(".energy-results");
  const values = results.querySelectorAll("strong");
  const bars = results.querySelectorAll("i");
  const labels = results.querySelectorAll(".energy-legend span");

  function update() {
    const seconds = fields.elapsed.valueAsNumber;
    const awake = fields.awake.valueAsNumber;
    const asleep = seconds - awake;
    results.hidden = true;
    if (!form.checkValidity() || seconds <= 0 || asleep < 0) {
      error.textContent = "Use nonnegative values, a positive window and an awake time within the window.";
      return;
    }
    // Each contribution is in mW averaged across the entire window.
    const parts = [3.3 * fields.active.valueAsNumber * (awake / seconds),
                   3.3 * fields.sleep.valueAsNumber * (asleep / seconds),
                   fields.other.valueAsNumber];
    const total = parts[0] + parts[1] + parts[2];
    const energy = total * seconds / 3600;
    if (!Number.isFinite(energy) || !Number.isFinite(total * 24)) {
      error.textContent = "Values exceed the calculator's range.";
      return;
    }
    error.textContent = "";
    values[0].textContent = energy.toFixed(4) + " mWh";
    values[1].textContent = total.toFixed(2) + " mW";
    values[2].textContent = (total * 24 / 1000).toFixed(3) + " Wh";
    const names = ["Awake", "Sleep", "Other loads"];
    parts.forEach((power, i) => {
      bars[i].style.width = (total ? power / total * 100 : 0) + "%";
      labels[i].textContent = names[i] + " " + power.toFixed(2) + " mW";
    });
    results.hidden = false;
  }
  form.addEventListener("input", event => {
    if (event.target === fields.clock) fields.active.value = currents[fields.clock.value];
    update();
  });
  // The reset event fires before the browser restores the default fields.
  form.addEventListener("reset", () => setTimeout(update, 0));
  form.addEventListener("submit", event => event.preventDefault());
  update();
})();
