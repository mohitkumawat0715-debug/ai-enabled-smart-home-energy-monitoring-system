# Step 8/10: Alerts, Automations & Grafana Peak Bands

Files created:
- [helpers.yaml](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/homeassistant/helpers.yaml) — All UI-configurable `input_number` thresholds + `input_boolean` state flag (zero hardcoded limits).
- [automations.yaml](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/homeassistant/automations.yaml) — All 4 production automations ready to paste into Home Assistant.

---

## 1. How the Washing Machine `for` Duration + State Machine Prevents False Positives

Modern washing machines pause for 30–120 seconds between wash, soak, drain, and spin phases, causing power to drop temporarily to `2–4 W`.
- **Step 1 (`energy_washer_mark_running`)**: Requires power `> input_number.washer_running_threshold` (`200 W`) **continuously for `10 minutes`** before flipping `input_boolean.washer_cycle_active` to `on`. Brief power-on tests or HA restarts never arm the alert.
- **Step 2 (`energy_washer_cycle_complete`)**: Only triggers when power drops `< input_number.washer_done_threshold` (`5 W`) **continuously for `3 minutes`** *and* `washer_cycle_active == on`. Any 1–2 minute soak/drain pause resets the 3-minute timer automatically, eliminating false "Done!" alerts.

---

## 2. Grafana Peak Bands (Red Background When > 3000 W During 6 PM–10 PM)

### 2.1 Flux Query (Tags Peak Hours `18:00–22:00` IST)
Add this query to a Grafana **Time series** panel to compute total power and emit a `peak_alert_w` series only during `6 PM – 10 PM` when `> 3000 W`:

```flux
import "date"
import "timezone"

option location = timezone.location(name: "Asia/Kolkata")

totalPower = from(bucket: "energy")
  |> range(start: v.timeRangeStart, stop: v.timeRangeStop)
  |> filter(fn: (r) => r._measurement == "energy_telemetry" and r._field == "power_w")
  |> aggregateWindow(every: 1m, fn: mean, createEmpty: false)
  |> group(columns: ["_time"])
  |> sum()
  |> group()

// Series 1: Continuous Total Power (W)
totalPower
  |> map(fn: (r) => ({r with _field: "total_power_w"}))
  |> yield(name: "Total Power (W)")

// Series 2: Peak-Hours Overload Band (18:00-22:00 IST & > 3000W)
totalPower
  |> filter(fn: (r) => {
      h = date.hour(t: r._time)
      return h >= 18 and h < 22 and r._value > 3000.0
  })
  |> map(fn: (r) => ({r with _field: "peak_overload_w"}))
  |> yield(name: "Peak Overload (>3000W, 6-10PM)")
```

### 2.2 Grafana Panel Thresholds & Field Override Config
In Grafana Panel Editor → **Standard options / Thresholds**:
- **Thresholds**: Base = `green`, Add threshold `3000` = `red`.
- **Show thresholds**: Set **Graph styles → Show thresholds** = **`As filled regions`** (shades the background red above 3000 W).
- **Field Override** (for `Peak Overload (>3000W, 6-10PM)`):
  ```json
  {
    "matcher": { "id": "byName", "options": "Peak Overload (>3000W, 6-10PM)" },
    "properties": [
      { "id": "color", "value": { "mode": "fixed", "fixedColor": "red" } },
      { "id": "custom.drawStyle", "value": "bars" },
      { "id": "custom.fillOpacity", "value": 40 },
      { "id": "custom.lineWidth", "value": 2 }
    ]
  }
  ```

---

## 3. Notification Setup (HA Companion App)

### 3.1 Setup Steps (Android & iOS)
1. Install **Home Assistant Companion App** from Google Play Store / Apple App Store.
2. Sign in to your Home Assistant instance → the app automatically registers a service named `notify.mobile_app_<phone_model>` (find exact name under **Developer Tools → Actions → search `notify.mobile_app`**).
3. Replace `notify.mobile_app_your_phone` in [automations.yaml](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/homeassistant/automations.yaml) with your device's exact service name.

### 3.2 Notification Types Compared
| Type | Behavior | When to Use |
| :--- | :--- | :--- |
| **Normal Notify** (`notify.mobile_app_*`) | Standard phone banner/chime; respects Do Not Disturb (DND) and Android Doze | Standby load alert (Automation 1), Washing machine done (Automation 2) |
| **Critical Notify** (`priority: high`, `ttl: 0`, `channel: alarm_stream` / iOS `critical: 1`) | Wakes phone immediately, bypasses DND/silent mode | Peak VA overload (Automation 3), Geyser left ON > 60 min (Automation 4) |
| **Persistent Notification** (`persistent_notification.create`) | Stays pinned in Home Assistant sidebar bell until manually dismissed | Paired with Critical alerts so warnings aren't missed if swiped away on phone |

---

## 4. Fast Testing Procedure (Without Waiting 30–60 Minutes)

You can verify every automation in **under 2 minutes** using HA Developer Tools:

1. **Test Condition & Action Immediately (`Developer Tools → States`)**:
   - Open **Developer Tools → States**.
   - Select `sensor.total_home_power` → set State to `150` → click **Set State**.
   - Select `sensor.circuit_2_power` and `sensor.circuit_3_power` → set both to `10`.
   - To bypass the 30-min wait during testing: temporarily change `for: minutes: 30` to `for: seconds: 5` (or call `automation.trigger` under **Developer Tools → Actions** with `skip_condition: false` to test conditions + notification formatting immediately!).
2. **Test Washing Machine State Machine**:
   - Set `input_boolean.washer_cycle_active` to `on` in **Developer Tools → States**.
   - Set `sensor.circuit_3_power` to `3` (with `for: seconds: 5` temporarily) → confirm notification fires and `washer_cycle_active` resets to `off`.
3. **Test Peak Hours Alert**:
   - Set `sensor.total_home_apparent_power` to `3250` → verify critical phone notification + HA persistent notification fire during 18:00–22:00.
4. **Restore Production Timers**: Change any temporary `seconds: 5` back to `minutes: 30 / 10 / 3 / 1 / 60` and reload Automations.

---

## 5. False-Positive Prevention Table

| Automation | False Trigger Cause | Prevention Implemented |
| :--- | :--- | :--- |
| **1. Standby / Vampire Load** | AC or washing machine running overnight legitimately pulls > 100 W | Checks `circuit_2_power` (AC) & `circuit_3_power` (Washer) `< input_number.major_appliance_idle_threshold` (50 W) + `30 min` continuous duration |
| **2. Washing Machine Complete** | Soak/drain pauses drop power to ~3 W for 1–2 min; HA reboot sees power < 5 W | 2-stage `input_boolean.washer_cycle_active` requires `> 200 W` for `10 min` first, then `< 5 W` continuously for `3 min` |
| **3. Peak Hours VA Limit** | Compressor/motor startup inrush spikes > 3000 VA for 2–5 seconds | `for: minutes: 1` debounce filters transient inrush spikes; restricted strictly to `18:00–22:00` |
| **4. Geyser Left ON Anomaly** | Normal 15–30 min hot-water heating cycle | `for: minutes: 60` continuous draw above `1000 W` catches only forgotten/stuck-thermostat heaters; `mode: single` prevents spam |
