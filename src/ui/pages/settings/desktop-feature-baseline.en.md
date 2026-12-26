# nuclearboat desktop feature baseline · V5

The desktop prototype was frozen on 25 December 2026. Its feature IDs also identify individual changes to the desktop client. Implementation and release checks are tracked separately.

**Local** actions run in the browser. **Simulated** actions use samples or timers. **Preferences** save a choice. The prototype does not start the proxy engine, change system networking or download subscriptions.

## 01 Window and layout

| ID | Feature | Expected behavior |
| --- | --- | --- |
| SYS-01 | Window · Local | Use the lowercase name nuclearboat and dark theme A. The sidebar contains Home, Profiles, Data and Settings. Subpages replace the right pane. Back returns one level. Home and Profiles have a plus button at the top right. Drag the integrated title bar to move the window or double-click to maximize and restore. Resize from the edges or corners. |
| SYS-02 | List density · Local | A 996 × 662 window fits ten full node rows at 38 px. Use 14 px titles and 11 px details. Show node protocols and transport options, subscription update times, local group counts, and profile timestamps and sizes or a sample label. Truncate long names, preserve actions and omit permanent instructions. |
| SYS-03 | Keyboard · Local | Ctrl+Enter toggles the connection. Ctrl+F searches. Alt+N adds an item. Alt+T tests all nodes. Alt+1 through Alt+4 switch pages. Esc dismisses a dialog, goes back or closes search. |

## 02 Home

| ID | Feature | Expected behavior |
| --- | --- | --- |
| HOME-01 | First use · Simulated | An empty list offers subscription, manual entry, QR scan and file import. Validate the HTTP or HTTPS subscription URL and confirm the preview. Select the first imported node and stay disconnected. QR scan inserts a sample. |
| HOME-02 | Add node · Simulated | The plus button starts with a subscription. Manual forms cover Shadowsocks, VLESS, Trojan, SOCKS5 and HTTP. Validate the server and port from 1 to 65535. Optional fields include a remark and password. Advanced options include UDP, insecure connections and TCP Fast Open. Subscriptions also offer a limit, user agent and name filter. Preserve the form when no nodes match. The protocol list describes the forms only. |
| HOME-03 | Selection and details · Local | Click a name to choose one node. After confirmation, an orange dot appears beside the flag and the row is shaded. The information button opens Edit node with the relevant address, port, credentials, transport options and remark. Save or go back from the header. Preserve the group, latency and favorite status. Opening or editing a node leaves the connection unchanged. Stored credentials stay hidden. Enter replacements manually. Read-only sources show details. |
| HOME-04 | Connect and switch · Simulated | Selecting a node while disconnected changes the target. Use the switch to connect or cancel. When connected, replace the active node only after success. Keep the connection if the new node times out and fallback is off. The top name opens connection details, including the target, route, duration, speed and an option to return to the previous node. |
| HOME-05 | Connectivity test · Simulated | Click a latency value to test one node or run a test for all. Each row shows progress, milliseconds or a timeout. Testing leaves the active node unchanged. Omit comparisons and recommendations. The method is shared with SET-02. |
| HOME-06 | Search and sort · Local | Search names, protocols, regions or groups. Sort by original order, latency or name. More contains Locate current node, Favorites only, Collapse all or Expand all, and Edit node list. Locating clears filters and opens the group. |
| HOME-07 | Groups · Local | Collapse individual groups. Rename subscriptions or confirm their deletion. Reject duplicate names. Removing the active group disconnects its node. Local groups have no subscription refresh action. |
| HOME-08 | Subscription refresh · Simulated | Update one subscription or all. A successful update changes the timestamp. On failure keep the nodes, current connection and last successful time. Open the failed update to change the URL and retry. |
| HOME-09 | Global routing · Simulated | Select Rule, Proxy, Direct or Scenario. For public Wi-Fi, home Wi-Fi and office networks, assign one of the first three modes. Direct retains the selected node. Check availability when returning to Proxy. |
| HOME-10 | Fallback and interruption · Simulated | Fallback starts off. When enabled, choose the available node with the lowest latency in the specified group or the current group. Never switch to Direct automatically. After an interruption, open the connection row to retry or choose another node. |
| HOME-11 | Pause · Simulated | Pause for five minutes from connection details. Show the resume time and allow an early resume or cancellation. Turning off the connection manually cancels scheduled reconnection. |
| HOME-12 | Offline · Simulated | Retain latency values and pause tests and subscription refreshes. Retry once when the network returns unless the user canceled reconnection. |
| HOME-13 | Edit node list · Desktop addition | Open the editor from More. Select multiple rows with circles. A dash marks a partially selected group. Collapse groups from their arrows or the header. Done, the close button and Esc end editing. Keep the connection target unchanged. Delete, copy and drag handles are disabled until supported. |

## 03 Profiles

| ID | Feature | Expected behavior |
| --- | --- | --- |
| CONF-01 | Create and import · Simulated | Import accepts a URL. The plus button also offers new profiles and local files. Use only file names, sizes or sample rules. Importing neither adds nodes nor activates the profile. |
| CONF-02 | Active profile · Local | Click a file name or activate it from its details. A check mark follows the active file. Details show rules in match order. |
| CONF-03 | Default profile · Local | Set the default in details. Move the orange dot and keep the active check mark unchanged. Confirm Restore default profile to activate the default while preserving imported profiles. |
| CONF-04 | Test rules · Local | Predict routing for a domain or URL without visiting it. Sample profiles send .local directly. The default profile also sends .cn directly and work.conf adds .office.example. Other domains use the proxy. Show the matching rule and any routing override. Confirm before applying the profile and retesting. |

## 04 Data

| ID | Feature | Expected behavior |
| --- | --- | --- |
| DATA-01 | Logs · Simulated | View and clear proxy and DNS logs separately. Confirm each clear. Auto-delete saves a preference of 24 hours, 7 days, 30 days or off. |
| DATA-02 | Import nodes · Local | Accept a demo JSON array of 1 to 500 entries up to 1 MiB. Validate names and manual protocols. Add entries to the local group. Skip duplicate names by default. Overwrite and automatic renaming are mutually exclusive. |
| DATA-03 | Export and clear · Local | Export names, protocols and groups only. This export omits credentials. Confirming deletion removes all nodes and groups and disconnects. Cancel leaves everything intact. |
| DATA-04 | Statistics · Simulated | Today and Last 7 days show upload and download totals with a chart for the chosen period. |
| DATA-05 | Device transfer · Simulated | Pass a sample list through the import flow. The simulation performs no network discovery and opens no listening port. |

## 05 Settings

General contains language and latency testing. Updates groups profiles, subscriptions and the GeoLite2 database. Other contains three preferences and About. Enable only available actions and display confirmed values.

| ID | Feature | Expected behavior |
| --- | --- | --- |
| SET-01 | Language · Preference | New installations open in English. Choose System default, Simplified Chinese or English. The entire window switches after confirmation and remembers the selection on restart. |
| SET-02 | Latency test method · Preference | Select TCP, HTTP or ICMP. Home and Settings share one preference. The prototype simulates the tests. |
| SET-03 | Update interval · Preference | Set profiles, subscriptions and GeoLite2 to manual, every six hours, daily or weekly. The prototype has no background scheduler. |
| SET-04 | Other · Preferences and local actions | Save VPN reminders, gentle policy and the exclusion for 0.0.0.0/31. Turn Light mode on or off to switch between light and dark. The confirmed choice persists after restart. About opens the features, visual guide and design notes. |

## 06 Scope

- Home and Profiles omit the top-left scan button. The empty state and add flow retain the simulated scan. Import remains in Data and the add flow.
- Wi-Fi upload, modules, widgets, shortcuts, diagnostics, additional appearance options, tunnel and permission sections and module updates are deferred. Hidden items in samples are outside this baseline.
- The main prototype opens with a connected example. First use is available as a separate scenario. Reloading resets nodes, profiles, logs and recovery plans. The main window saves preferences when browser storage permits. Isolated scenarios leave them untouched.
- Regression checks cover the first connection, a slow meeting, a pause, a network change, an interruption, going offline, a failed refresh and routing diagnosis. Real network behavior requires separate verification.
