/* SPDX-License-Identifier: MPL-2.0 */
(function () {
  function ready(fn) {
    if (document.readyState === "loading") {
      document.addEventListener("DOMContentLoaded", fn);
    } else {
      fn();
    }
  }

  function trim(str) {
    return String(str || "").replace(/[\r\n]+/g, "").replace(/^\s+|\s+$/g, "");
  }

  function utf8ByteLength(str) {
    var bytes = 0;
    for (var i = 0; i < str.length; i += 1) {
      var code = str.charCodeAt(i);
      if (code <= 0x7f) {
        bytes += 1;
      } else if (code <= 0x7ff) {
        bytes += 2;
      } else if (code >= 0xd800 && code <= 0xdbff && i + 1 < str.length) {
        var next = str.charCodeAt(i + 1);
        if (next >= 0xdc00 && next <= 0xdfff) {
          bytes += 4;
          i += 1;
        } else {
          bytes += 3;
        }
      } else {
        bytes += 3;
      }
    }
    return bytes;
  }

  function parseIPv4(str) {
    if (!/^(?:\d{1,3}\.){3}\d{1,3}$/.test(str)) {
      return null;
    }
    var parts = str.split(".");
    var val = 0;
    for (var i = 0; i < 4; i += 1) {
      if (parts[i].length > 1 && parts[i].charAt(0) === "0") {
        return null;
      }
      var n = parseInt(parts[i], 10);
      if (isNaN(n) || n < 0 || n > 255) {
        return null;
      }
      val = ((val * 256) + n);
    }
    return val;
  }

  function isValidNetmask(str) {
    var num = parseIPv4(str);
    if (num === null || num === 0) {
      return false;
    }
    var mask = num >>> 0;
    var inv = (~mask) >>> 0;
    return ((inv & (inv + 1)) >>> 0) === 0;
  }

  function isValidHostname(str) {
    if (!str || str.length > 63 || !/^[A-Za-z0-9.-]+$/.test(str)) {
      return false;
    }
    var labels = str.split(".");
    for (var i = 0; i < labels.length; i += 1) {
      var label = labels[i];
      if (!label || label.length > 63) {
        return false;
      }
      if (label.charAt(0) === "-" || label.charAt(label.length - 1) === "-") {
        return false;
      }
    }
    return true;
  }

  function getVisibleLinks() {
    var all = document.querySelectorAll("a.deneb-zoom");
    var visible = [];
    for (var i = 0; i < all.length; i += 1) {
      var card = all[i].closest(".deneb-screen");
      if (card && card.hidden) {
        continue;
      }
      visible.push(all[i]);
    }
    return visible;
  }

  function initLightbox() {
    var dialog = document.createElement("dialog");
    dialog.className = "deneb-zoom-dialog";
    dialog.setAttribute("aria-label", "Touchscreen preview");
    dialog.innerHTML =
      '<div class="deneb-zoom-shell">' +
      '  <div class="deneb-zoom-header">' +
      '    <div class="deneb-zoom-meta">' +
      '      <span class="deneb-zoom-spec">320×240 LVGL</span>' +
      '      <span class="deneb-zoom-title"></span>' +
      '      <span class="deneb-zoom-count"></span>' +
      "    </div>" +
      '    <form method="dialog"><button type="submit" class="deneb-zoom-close" aria-label="Close preview">Close ×</button></form>' +
      "  </div>" +
      '  <div class="deneb-zoom-stage">' +
      '    <img alt="">' +
      "  </div>" +
      '  <div class="deneb-zoom-footer">' +
      '    <p class="deneb-zoom-caption"></p>' +
      '    <div class="deneb-zoom-nav">' +
      '      <button type="button" class="deneb-zoom-step" data-step="-1" aria-label="Previous screen">← Prev</button>' +
      '      <button type="button" class="deneb-zoom-step" data-step="1" aria-label="Next screen">Next →</button>' +
      "    </div>" +
      "  </div>" +
      "</div>";
    document.body.appendChild(dialog);

    var img = dialog.querySelector("img");
    var titleEl = dialog.querySelector(".deneb-zoom-title");
    var countEl = dialog.querySelector(".deneb-zoom-count");
    var captionEl = dialog.querySelector(".deneb-zoom-caption");
    var navEl = dialog.querySelector(".deneb-zoom-nav");
    var prevBtn = dialog.querySelector('[data-step="-1"]');
    var nextBtn = dialog.querySelector('[data-step="1"]');
    var activeLinks = [];
    var activeIndex = -1;

    function renderIndex(index) {
      if (!activeLinks.length) {
        return;
      }
      if (index < 0) {
        index = activeLinks.length - 1;
      } else if (index >= activeLinks.length) {
        index = 0;
      }
      activeIndex = index;
      var link = activeLinks[activeIndex];
      var thumb = link.querySelector("img");
      var card = link.closest(".deneb-screen");
      var heading = card ? card.querySelector("h3") : null;
      var desc = card ? card.querySelector("p") : null;
      var title = link.getAttribute("data-title") || (heading ? heading.textContent : "") || (thumb ? thumb.alt : "");
      var caption = link.getAttribute("data-caption") || (desc ? desc.textContent : "");

      img.src = link.href;
      img.alt = thumb ? thumb.alt : title;
      titleEl.textContent = title;
      captionEl.textContent = caption;
      if (activeLinks.length > 1) {
        countEl.textContent = String(activeIndex + 1) + " / " + String(activeLinks.length);
        navEl.hidden = false;
      } else {
        countEl.textContent = "";
        navEl.hidden = true;
      }
    }

    function showZoom(link) {
      if (typeof dialog.showModal !== "function") {
        return false;
      }
      activeLinks = getVisibleLinks();
      var idx = activeLinks.indexOf(link);
      if (idx === -1) {
        activeLinks = [link];
        idx = 0;
      }
      renderIndex(idx);
      if (!dialog.open) {
        dialog.showModal();
      }
      return true;
    }

    document.addEventListener("click", function (event) {
      var link = event.target.closest("a.deneb-zoom");
      if (!link) {
        return;
      }
      if (!showZoom(link)) {
        return;
      }
      event.preventDefault();
    });

    prevBtn.addEventListener("click", function () {
      renderIndex(activeIndex - 1);
    });

    nextBtn.addEventListener("click", function () {
      renderIndex(activeIndex + 1);
    });

    dialog.addEventListener("keydown", function (event) {
      if (!dialog.open || activeLinks.length < 2) {
        return;
      }
      if (event.key === "ArrowLeft") {
        event.preventDefault();
        renderIndex(activeIndex - 1);
      } else if (event.key === "ArrowRight") {
        event.preventDefault();
        renderIndex(activeIndex + 1);
      }
    });

    dialog.addEventListener("click", function (event) {
      if (event.target === dialog) {
        dialog.close();
      }
    });
  }

  function initScreenFilters() {
    var bar = document.querySelector("[data-screen-filters]");
    if (!bar) {
      return;
    }
    var buttons = bar.querySelectorAll("button[data-filter]");
    var searchInput = bar.querySelector("[data-screen-search]");
    var cards = document.querySelectorAll(".deneb-catalog .deneb-screen");
    var status = document.querySelector("[data-screen-count]");
    var emptyState = document.querySelector("[data-screen-empty]");
    var activeGroup = "all";

    function applyFilter() {
      var query = searchInput ? trim(searchInput.value).toLowerCase() : "";
      var shown = 0;
      for (var i = 0; i < cards.length; i += 1) {
        var cat = cards[i].getAttribute("data-category") || "";
        var text = (cards[i].textContent || "").toLowerCase();
        var catMatch = activeGroup === "all" || cat === activeGroup;
        var textMatch = !query || text.indexOf(query) !== -1;
        var match = catMatch && textMatch;
        cards[i].hidden = !match;
        if (match) {
          shown += 1;
        }
      }
      for (var j = 0; j < buttons.length; j += 1) {
        var isCurrent = buttons[j].getAttribute("data-filter") === activeGroup;
        buttons[j].setAttribute("aria-pressed", isCurrent ? "true" : "false");
        if (isCurrent) {
          buttons[j].classList.add("is-active");
        } else {
          buttons[j].classList.remove("is-active");
        }
      }
      if (status) {
        status.textContent = "Showing " + String(shown) + " of " + String(cards.length);
      }
      if (emptyState) {
        emptyState.hidden = shown > 0;
      }
    }

    bar.addEventListener("click", function (event) {
      var btn = event.target.closest("button[data-filter]");
      if (!btn) {
        return;
      }
      activeGroup = btn.getAttribute("data-filter") || "all";
      applyFilter();
    });

    if (searchInput) {
      searchInput.addEventListener("input", applyFilter);
    }
  }

  function copyViaTextarea(text) {
    var area = document.createElement("textarea");
    area.value = text;
    area.setAttribute("readonly", "");
    area.style.position = "fixed";
    area.style.opacity = "0";
    document.body.appendChild(area);
    area.select();
    var ok;
    try {
      ok = Boolean(document.execCommand("copy"));
    } catch (err) {
      ok = false;
    }
    document.body.removeChild(area);
    return ok;
  }

  function downloadFile(filename, text) {
    var blob = new Blob([text], { type: "text/plain;charset=utf-8" });
    var url = URL.createObjectURL(blob);
    var a = document.createElement("a");
    a.href = url;
    a.download = filename;
    document.body.appendChild(a);
    a.click();
    document.body.removeChild(a);
    window.setTimeout(function () {
      URL.revokeObjectURL(url);
    }, 1000);
  }

  function normalizeTokenList(str) {
    var parts = trim(str).split(/[\s,;]+/);
    var out = [];
    for (var i = 0; i < parts.length; i += 1) {
      if (parts[i]) {
        out.push(parts[i]);
      }
    }
    return out;
  }

  function isValidWpaPsk(str) {
    if (/^[0-9A-Fa-f]{64}$/.test(str)) {
      return true;
    }
    if (str.length < 8 || str.length > 63) {
      return false;
    }
    for (var i = 0; i < str.length; i += 1) {
      var code = str.charCodeAt(i);
      if (code < 0x20 || code > 0x7e) {
        return false;
      }
    }
    return true;
  }

  function isValidWepKey(str) {
    if (/^([0-9A-Fa-f]{10}|[0-9A-Fa-f]{26})$/.test(str)) {
      return true;
    }
    return (str.length === 5 || str.length === 13) && /^[\x20-\x7e]+$/.test(str);
  }

  function initTabHashSync() {
    function activateHashTarget() {
      if (!window.location || !window.location.hash) {
        return;
      }
      var raw = window.location.hash.slice(1);
      if (!raw) {
        return;
      }
      var id;
      try {
        id = decodeURIComponent(raw);
      } catch (err) {
        id = raw;
      }
      var target = document.getElementById(id);
      if (!target) {
        return;
      }
      var panel = target.closest(".hextra-tabs-panel");
      if (panel) {
        var tabId = panel.getAttribute("aria-labelledby");
        var tabBtn = tabId ? document.getElementById(tabId) : null;
        if (tabBtn && tabBtn.getAttribute("data-state") !== "selected") {
          tabBtn.click();
        }
      }
      if (typeof target.scrollIntoView === "function") {
        target.scrollIntoView();
      }
    }

    if (document.readyState === "complete") {
      activateHashTarget();
    } else {
      document.addEventListener("DOMContentLoaded", activateHashTarget);
    }
    if (typeof window.addEventListener === "function") {
      window.addEventListener("hashchange", activateHashTarget);
    }
  }

  function validateNetFields(kind, map, ipVal) {
    var errors = [];
    var ssidVal = map.ssid ? trim(map.ssid.value) : "";
    var passVal = map.password ? trim(map.password.value) : "";
    var encVal = map.encryption ? trim(map.encryption.value).toLowerCase() : "";
    var countryVal = map.country ? trim(map.country.value) : "";
    var hostVal = map.hostname ? trim(map.hostname.value) : "";
    var maskVal = map.netmask ? trim(map.netmask.value) : "";
    var gwVal = map.gateway ? trim(map.gateway.value) : "";
    var dnsTokens = map.dns ? normalizeTokenList(map.dns.value) : [];
    var dnsVal = dnsTokens.join(" ");
    var ntpTokens = map.ntp ? normalizeTokenList(map.ntp.value) : [];
    var ntpVal = ntpTokens.join(" ");

    if (kind === "wifi") {
      if (!ssidVal) {
        errors.push("SSID is required; the printer rejects wifi.txt without an ssid= entry.");
      } else if (utf8ByteLength(ssidVal) > 32) {
        errors.push("SSID exceeds the 32-byte Wi-Fi limit.");
      }
      if (utf8ByteLength(passVal) > 127) {
        errors.push("Password exceeds the 127-byte firmware parser limit.");
      }
      var effectiveEnc = (!encVal || encVal === "auto") ? (passVal ? "psk2" : "none") : encVal;
      if ((encVal === "psk2" || encVal === "psk" || encVal === "sae" || encVal === "wep") && !passVal) {
        errors.push("Password is required when encryption is set to " + encVal + ".");
      } else if ((effectiveEnc === "psk2" || effectiveEnc === "psk") && passVal && !isValidWpaPsk(passVal)) {
        errors.push("WPA/WPA2 password must be 8–63 printable ASCII characters or a 64-character hex PSK.");
      } else if (effectiveEnc === "wep" && passVal && !isValidWepKey(passVal)) {
        errors.push("WEP key must be 5 or 13 printable ASCII characters or 10 or 26 hex digits.");
      }
      if (encVal === "none" && passVal) {
        errors.push("Clear the password when using open (none) encryption.");
      }
      if (countryVal && !/^[A-Za-z]{2}$/.test(countryVal)) {
        errors.push("Country code must be a 2-letter code such as US.");
      }
    }

    if (hostVal) {
      if (utf8ByteLength(hostVal) > 63) {
        errors.push("Hostname exceeds the 63-byte firmware parser limit.");
      } else if (!isValidHostname(hostVal)) {
        errors.push("Hostname may only contain letters, digits, hyphens, and dots.");
      }
    }

    if (ipVal) {
      if (utf8ByteLength(ipVal) > 47 || parseIPv4(ipVal) === null) {
        errors.push("Static IP must be a valid IPv4 address (for example 192.168.1.100).");
      }
      if (maskVal && (utf8ByteLength(maskVal) > 47 || !isValidNetmask(maskVal))) {
        errors.push("Netmask must be a valid IPv4 subnet mask (for example 255.255.255.0).");
      }
      if (gwVal && (utf8ByteLength(gwVal) > 47 || parseIPv4(gwVal) === null)) {
        errors.push("Gateway must be a valid IPv4 address (for example 192.168.1.1).");
      }
      if (dnsVal) {
        if (utf8ByteLength(dnsVal) > 127) {
          errors.push("DNS list exceeds the 127-byte firmware parser limit.");
        } else {
          for (var d = 0; d < dnsTokens.length; d += 1) {
            if (parseIPv4(dnsTokens[d]) === null) {
              errors.push("Each DNS entry must be a valid IPv4 address.");
              break;
            }
          }
        }
      }
    }

    if (ntpVal) {
      if (utf8ByteLength(ntpVal) > 127) {
        errors.push("NTP list exceeds the 127-byte firmware parser limit.");
      } else {
        for (var n = 0; n < ntpTokens.length; n += 1) {
          if (parseIPv4(ntpTokens[n]) === null && !isValidHostname(ntpTokens[n])) {
            errors.push("Each NTP server must be a valid hostname or IPv4 address.");
            break;
          }
        }
      }
    }

    return errors;
  }

  function initNetBuilders() {
    var builders = document.querySelectorAll("[data-net-builder]");
    for (var i = 0; i < builders.length; i += 1) {
      setupNetBuilder(builders[i]);
    }
  }

  function setupNetBuilder(root) {
    var kind = root.getAttribute("data-net-builder");
    var filename = kind === "eth" ? "eth.txt" : "wifi.txt";
    var output = root.querySelector("[data-builder-output]");
    var statusEl = root.querySelector("[data-builder-status]");
    var copyBtn = root.querySelector("[data-builder-copy]");
    var dlBtn = root.querySelector("[data-builder-download]");
    var presets = root.querySelectorAll("button[data-preset]");
    var fields = root.querySelectorAll("[data-field]");
    var copySeq = 0;
    var copyTimer = null;
    var copyInFlight = false;
    var pendingCopy = null;

    function fieldMap() {
      var map = {};
      for (var i = 0; i < fields.length; i += 1) {
        var name = fields[i].getAttribute("data-field");
        map[name] = fields[i];
      }
      return map;
    }

    function clearPresets() {
      for (var p = 0; p < presets.length; p += 1) {
        presets[p].classList.remove("is-active");
        presets[p].setAttribute("aria-pressed", "false");
      }
    }

    function cancelPendingCopy() {
      copySeq += 1;
      pendingCopy = null;
      if (copyTimer !== null) {
        window.clearTimeout(copyTimer);
        copyTimer = null;
      }
      if (copyBtn) {
        copyBtn.textContent = copyBtn.getAttribute("data-label") || "Copy";
      }
    }

    function showCopyFeedback(seq, ok) {
      if (seq !== copySeq || !copyBtn) {
        return;
      }
      var original = copyBtn.getAttribute("data-label") || "Copy";
      copyBtn.textContent = ok ? "Copied ✓" : "Copy failed";
      if (copyTimer !== null) {
        window.clearTimeout(copyTimer);
      }
      copyTimer = window.setTimeout(function () {
        if (seq !== copySeq) {
          return;
        }
        copyBtn.textContent = original;
        copyTimer = null;
      }, 1600);
    }

    function runCopyJob(job) {
      copyInFlight = true;

      function finish(ok) {
        copyInFlight = false;
        if (pendingCopy && pendingCopy.seq === copySeq) {
          var nextJob = pendingCopy;
          pendingCopy = null;
          runCopyJob(nextJob);
          return;
        }
        pendingCopy = null;
        showCopyFeedback(job.seq, ok);
      }

      if (navigator.clipboard && typeof navigator.clipboard.writeText === "function") {
        navigator.clipboard.writeText(job.text).then(function () {
          finish(true);
        }, function () {
          if (job.seq !== copySeq || (pendingCopy && pendingCopy.seq === copySeq)) {
            finish(false);
            return;
          }
          finish(copyViaTextarea(job.text));
        });
        return;
      }
      finish(copyViaTextarea(job.text));
    }

    function enqueueCopy(text) {
      copySeq += 1;
      var job = { seq: copySeq, text: text };
      if (copyTimer !== null) {
        window.clearTimeout(copyTimer);
        copyTimer = null;
      }
      if (copyInFlight) {
        pendingCopy = job;
        return;
      }
      runCopyJob(job);
    }

    function buildState() {
      var map = fieldMap();
      var warnings = [];
      var ipVal = map.ip ? trim(map.ip.value) : "";
      var errors = validateNetFields(kind, map, ipVal);

      if (errors.length) {
        return {
          valid: false,
          text: "# Fix the validation error below before copying or downloading " + filename + "\n",
          message: errors.join(" "),
          level: "error"
        };
      }

      var ignoredStatic = [];
      if (!ipVal) {
        var staticKeys = ["netmask", "gateway", "dns"];
        for (var s = 0; s < staticKeys.length; s += 1) {
          var sKey = staticKeys[s];
          if (map[sKey] && trim(map[sKey].value)) {
            ignoredStatic.push(sKey);
          }
        }
        if (ignoredStatic.length) {
          warnings.push(
            "DHCP mode (static IP blank): omitted " +
            ignoredStatic.join(", ") +
            " because Deneb uses DHCP-provided network settings unless ip= is set."
          );
        }
      }

      var lines = [];
      var order = kind === "eth"
        ? ["hostname", "ip", "netmask", "gateway", "dns", "ntp"]
        : ["ssid", "password", "encryption", "country", "hostname", "ip", "netmask", "gateway", "dns", "ntp"];

      for (var i = 0; i < order.length; i += 1) {
        var key = order[i];
        var el = map[key];
        if (!el) {
          continue;
        }
        if (!ipVal && (key === "netmask" || key === "gateway" || key === "dns")) {
          continue;
        }
        var val = (key === "dns" || key === "ntp")
          ? normalizeTokenList(el.value).join(" ")
          : trim(el.value);
        if (!val) {
          continue;
        }
        if (key === "encryption" && val.toLowerCase() === "auto") {
          continue;
        }
        if (key === "country") {
          val = val.toUpperCase();
        }
        var line = key + "=" + val;
        if (utf8ByteLength(line) > 254) {
          return {
            valid: false,
            text: "# Fix the validation error below before copying or downloading " + filename + "\n",
            message: "Line for " + key + " exceeds the 255-byte firmware line buffer.",
            level: "error"
          };
        }
        lines.push(line);
      }

      if (!lines.length && kind === "eth") {
        return {
          valid: true,
          text: "# Omit ip= to reset Ethernet to DHCP\n",
          message: warnings.join(" "),
          level: warnings.length ? "warn" : ""
        };
      }

      return {
        valid: true,
        text: lines.join("\n") + "\n",
        message: warnings.join(" "),
        level: warnings.length ? "warn" : ""
      };
    }

    function update() {
      var state = buildState();
      if (output) {
        output.textContent = state.text;
      }
      if (copyBtn) {
        copyBtn.disabled = !state.valid;
      }
      if (dlBtn) {
        dlBtn.disabled = !state.valid;
      }
      if (statusEl) {
        statusEl.textContent = state.message;
        statusEl.hidden = !state.message;
        statusEl.classList.toggle("is-error", state.level === "error");
        statusEl.classList.toggle("is-warn", state.level === "warn");
      }
      return state;
    }

    function applyPreset(name) {
      cancelPendingCopy();
      var map = fieldMap();
      var values = {};
      if (kind === "wifi") {
        if (name === "wpa2") {
          values = { ssid: "MyHomeWiFi", password: "MySecretPassword", encryption: "auto", country: "US", hostname: "", ip: "", netmask: "", gateway: "", dns: "", ntp: "" };
        } else if (name === "static") {
          values = { ssid: "OfficeNetwork", password: "OfficePass123", encryption: "psk2", country: "US", hostname: "Printer-3D-01", ip: "10.0.0.50", netmask: "255.255.255.0", gateway: "10.0.0.1", dns: "10.0.0.1 8.8.8.8", ntp: "0.us.pool.ntp.org 1.us.pool.ntp.org" };
        } else if (name === "wpa3") {
          values = { ssid: "SecureNetwork", password: "WPA3Passphrase", encryption: "sae", country: "US", hostname: "", ip: "", netmask: "", gateway: "", dns: "", ntp: "" };
        } else if (name === "open") {
          values = { ssid: "GuestNetwork", password: "", encryption: "none", country: "US", hostname: "", ip: "", netmask: "", gateway: "", dns: "", ntp: "" };
        }
      } else {
        if (name === "static") {
          values = { hostname: "", ip: "192.168.1.100", netmask: "255.255.255.0", gateway: "192.168.1.1", dns: "8.8.8.8", ntp: "" };
        } else if (name === "full") {
          values = { hostname: "Printer-3D-01", ip: "10.0.0.50", netmask: "255.255.255.0", gateway: "10.0.0.1", dns: "10.0.0.1 8.8.8.8", ntp: "0.us.pool.ntp.org 1.us.pool.ntp.org" };
        } else if (name === "dhcp") {
          values = { hostname: "", ip: "", netmask: "", gateway: "", dns: "", ntp: "" };
        }
      }
      for (var key in map) {
        if (Object.prototype.hasOwnProperty.call(values, key)) {
          map[key].value = values[key];
        }
      }
      for (var p = 0; p < presets.length; p += 1) {
        var active = presets[p].getAttribute("data-preset") === name;
        presets[p].classList.toggle("is-active", active);
        presets[p].setAttribute("aria-pressed", active ? "true" : "false");
      }
      update();
    }

    function onFieldEdit() {
      cancelPendingCopy();
      clearPresets();
      update();
    }

    for (var j = 0; j < fields.length; j += 1) {
      fields[j].addEventListener("input", onFieldEdit);
      fields[j].addEventListener("change", onFieldEdit);
    }

    root.addEventListener("click", function (event) {
      var presetBtn = event.target.closest("button[data-preset]");
      if (presetBtn) {
        applyPreset(presetBtn.getAttribute("data-preset"));
      }
    });

    if (copyBtn) {
      copyBtn.addEventListener("click", function () {
        var state = update();
        if (!state.valid) {
          return;
        }
        enqueueCopy(state.text);
      });
    }

    if (dlBtn) {
      dlBtn.addEventListener("click", function () {
        var state = update();
        if (!state.valid) {
          return;
        }
        downloadFile(filename, state.text);
      });
    }

    update();
  }

  ready(function () {
    initLightbox();
    initScreenFilters();
    initNetBuilders();
    initTabHashSync();
  });
})();
