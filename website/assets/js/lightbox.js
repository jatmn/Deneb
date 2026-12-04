/* SPDX-License-Identifier: MPL-2.0 */
(function () {
  function ready(fn) {
    if (document.readyState === "loading") {
      document.addEventListener("DOMContentLoaded", fn);
    } else {
      fn();
    }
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
      var query = searchInput ? searchInput.value.replace(/^\s+|\s+$/g, "").toLowerCase() : "";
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

  function copyText(text, onDone) {
    if (navigator.clipboard && typeof navigator.clipboard.writeText === "function") {
      navigator.clipboard.writeText(text).then(function () {
        onDone(true);
      }, function () {
        onDone(false);
      });
      return;
    }
    var area = document.createElement("textarea");
    area.value = text;
    area.setAttribute("readonly", "");
    area.style.position = "fixed";
    area.style.opacity = "0";
    document.body.appendChild(area);
    area.select();
    var ok;
    try {
      ok = document.execCommand("copy");
    } catch (err) {
      ok = false;
    }
    document.body.removeChild(area);
    onDone(ok);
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
    var copyBtn = root.querySelector("[data-builder-copy]");
    var dlBtn = root.querySelector("[data-builder-download]");
    var presets = root.querySelectorAll("button[data-preset]");
    var fields = root.querySelectorAll("[data-field]");

    function fieldMap() {
      var map = {};
      for (var i = 0; i < fields.length; i += 1) {
        var name = fields[i].getAttribute("data-field");
        map[name] = fields[i];
      }
      return map;
    }

    function buildText() {
      var map = fieldMap();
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
        var val = el.value.replace(/[\r\n]+/g, "").replace(/^\s+|\s+$/g, "");
        if (!val) {
          continue;
        }
        if (key === "encryption" && val === "auto") {
          continue;
        }
        lines.push(key + "=" + val);
      }
      if (!lines.length) {
        if (kind === "eth") {
          return "# Omit ip= to reset Ethernet to DHCP\n";
        }
        return "# Enter at least ssid= above\n";
      }
      return lines.join("\n") + "\n";
    }

    function update() {
      if (output) {
        output.textContent = buildText();
      }
    }

    function applyPreset(name) {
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

    for (var j = 0; j < fields.length; j += 1) {
      fields[j].addEventListener("input", update);
      fields[j].addEventListener("change", update);
    }

    root.addEventListener("click", function (event) {
      var presetBtn = event.target.closest("button[data-preset]");
      if (presetBtn) {
        applyPreset(presetBtn.getAttribute("data-preset"));
      }
    });

    if (copyBtn) {
      copyBtn.addEventListener("click", function () {
        var text = buildText();
        copyText(text, function (ok) {
          var original = copyBtn.getAttribute("data-label") || "Copy";
          copyBtn.textContent = ok ? "Copied ✓" : "Copy failed";
          window.setTimeout(function () {
            copyBtn.textContent = original;
          }, 1600);
        });
      });
    }

    if (dlBtn) {
      dlBtn.addEventListener("click", function () {
        downloadFile(filename, buildText());
      });
    }

    update();
  }

  ready(function () {
    initLightbox();
    initScreenFilters();
    initNetBuilders();
  });
})();
