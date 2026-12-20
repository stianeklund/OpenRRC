// SPDX-License-Identifier: GPL-3.0-or-later
function swapPwdMode(id, button) {
  var field = document.getElementById(id);
  if (field === null) { return; }
  if (field.type !== 'password') {
    field.type = 'password';
    button.innerHTML = 'Show';
  } else {
    field.type = 'text';
    button.innerHTML = 'Hide';
  }
}
function ipfnc(init, sel) {
  var ro = (sel != 0);
  var keys = ['IP', 'Netmask', 'Gateway', 'dnsserver'];
  var srcs = ['dhcpIP', 'dhcpNM', 'dhcpGW', 'dhcpDNS'];
  var on = document.getElementById('dhcpON');
  if (!ro && !init && on !== null && on.value == '1') {
    var valid = true;
    for (var i = 0; i < srcs.length; ++i) {
      var s = document.getElementById(srcs[i]);
      if (s === null || s.value.length < 7) { valid = false; break; }
    }
    if (valid && confirm('Use network parameters assigned by DHCP?')) {
      for (var i = 0; i < keys.length; ++i) {
        var k = document.getElementById(keys[i]);
        var s = document.getElementById(srcs[i]);
        if (k !== null && s !== null) { k.value = s.value; }
      }
    }
  }
  for (var i = 0; i < keys.length; ++i) {
    var el = document.getElementById(keys[i]);
    if (el !== null) { el.readOnly = ro; }
  }
}
// Settings tabs: navigate through the menu frame so the help frame and the menu mark follow.
function nav(a, help) {
  var m = parent.contents;
  if (m && m.change_frames) { m.change_frames(a.getAttribute('href'), help); return false; }
  return true;
}
window.addEventListener('load', function () {
  var r = document.querySelectorAll('.overview.status tr');
  for (var i = 0; i < r.length; ++i) {
    var c = r[i].cells[1];
    if (!c || c.className) { continue; }
    if (/^(OK|Excellent|Connected)/.test(c.textContent)) { c.className = 'ok'; }
    else if (/^(Faulty|Error|Stalled|Communication|SIP Error)/.test(c.textContent)) { c.className = 'bad'; }
  }
});
