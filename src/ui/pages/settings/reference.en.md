# nuclearboat desktop design notes

Home puts the current connection, routing choices, testing and node selection in one window. Three equal-height controls leave more room for the list. At 996 × 662 the reference fits three controls, one toolbar, a subscription header and ten complete node rows. The earlier design showed four.

## 1. Scale and evidence

Images 1–3 were supplied as 1992 × 1324 desktop PNGs. Images 4–9 were 1280 × 2781 mobile JPEGs. Dimensions below come from pixel scans and visual inspection. The earlier design was measured in a browser at the same size. Antialiased edges can span one or two source pixels.

- **Desktop.** A 24 px window control, title icons around 39 px, a 79 × 48 switch and Chinese glyphs 22 to 25 px high suggest a scale near 2×. The equivalent desktop window is 996 × 662. The image metadata alone does not establish the display scale. Desktop measurements below use the equivalent size unless marked as source pixels.
- **Mobile.** The common row height is about 142.5 source pixels. This provides a unit for comparing groups and controls. The phone model and any image resizing are unknown. The mobile examples inform hierarchy, forms and actions. Desktop layout omits the phone status bar, floating tab bar and oversized corners.
- **Limits.** A screenshot records labels, visible state, order and relative placement. Interaction results, permissions, update logic and recovery behavior require separate verification. The observations below document design inputs. The feature baseline defines the retained scope.

## 2. Desktop measurements

### Image 1 · Home

| Element | Source pixels | Equivalent desktop size and role |
| --- | --- | --- |
| Sidebar | x 0–491, divider near x 492 | 246 px, about 24.7% of the window. Home, Profiles, Data and Settings occupy the upper section. The lower section stays empty. |
| Navigation | Selected background x 20–471, y 55–111. Icon x 32–70. Text starts at x 83. | A 10 px inset at each side and a selection area about 226 × 28.5. Rows advance about 28 px. Icons are 19 px and text starts 41.5 px from the left. |
| Title | x 492–1991, y 0–133. Center near (1243, 94). Scan and plus icons at x 542 and 1943. | The main pane is about 750 px wide. Center the title within this pane. Its 67 px header includes about 27 px of system chrome. The action center is y 47, with 19 to 20 px icons about 25 px from each edge. |
| Controls | x 517–1968, y 159–385. Dividers at y 234 and 310. | Group starts at (258.5, 79.5), about 726 × 113.5. The gap below the title is 12.5 px. Three rows of about 37.8 px have centers at y 98.5, 136 and 174. |
| Toolbar | y 386–461. Four icons at x 1730–1933, centered on y 424. | A 38 px strip with right-aligned 15 px icons spaced about 26 to 31 px apart. The symbols resemble a signpost, document, refresh and more. The first two actions are uncertain. |
| Subscription | y 462–537. Chevron, name and last update on the left. Refresh and details on the right. | The 38 px row starts at y 231. Expand, refresh and details each have a separate target. |
| Nodes | First row y 538–613. Dividers every 75.5 px. Tenth row ends at y 1292. | First row at y 269. At 37.75 px per row, ten rows and about 15 px of the next row fit. Entries with instructional names still carry protocol and test data and count as nodes. |
| Leading column | Flags at x 542–578. Text at x 600–606. Dividers start at x 599. | A 19 px flag sits about 21 px from the group edge. Text and dividers start 41 px from the left, leaving the flag column clear. |
| Trailing column | Latency or timeout ends at x 1898. Information icon centered at x 1924, diameter 33. | Results end about 35 px from the right edge. The 16 to 17 px information icon sits about 22 px from the edge with a 5 px gap to the value. |
| Switch | x 1865–1943, y 173–220 | About 40 × 24. The row pairs the current target with a leading icon and a connection switch on the right. |
| Scrollbar | x 1976–1987. Thumb at y 137–294. | About 6 px wide, below the title bar. Keep navigation and title accessible as content scrolls. The screenshot does not establish whether the top three controls stay pinned. |

The active node named at the top is outside the visible part of the list. This image alone cannot establish the selected-row decoration. Green latency values and red timeouts are visible. There is no visible star, signal meter or separate list heading. Names stay on one line. The second line combines protocol, transport or related properties.

### Image 2 · Profiles

The reference shows scan and plus icons around the title. The first group at y 79.5–268.5 contains Restore default profile, Import, Wi-Fi upload, Modules and Test rules. Icons, labels and chevrons align. The Local files heading appears near y 298, with a file row at y 314–352 and a legend from y 358.5. The 45.5 px gap between groups includes the heading.

An 8 px orange dot marks the default. The file name starts about 19 px from the group edge. A second line contains the time and size. A separate check mark identifies the active file and an information button opens its details. The same file can show both markers. The remaining space is empty, with no visible scrollbar.

### Image 3 · Settings

The title is centered with no scan or add actions. A Language row at y 79.5–117.5 shows the default value. The Advanced group at y 163–352 contains the latency test method (TCP), widgets, shortcuts, diagnostics and appearance. The Tunnel group at y 397.5–624 contains on-demand connections, tunnel, proxy, TCP, UDP and Tailscale. A Permissions heading starts near y 653.5. Twelve full settings rows are visible.

The repeated 45.5 px gap contains a smaller heading close to the next group. Rows end with a value summary and chevron. The roughly 6 px scroll thumb at the right leaves the same column width throughout the page.

### Type, color and shape

| Element | Observation | Initial desktop guidance |
| --- | --- | --- |
| Header | Chinese glyphs around 12.5 px high, Latin glyphs about 11 px and bold | Use 14 px at weight 600–650. Center in the main pane and keep the lowercase brand. |
| Navigation and titles | White, medium-bold glyphs 11 to 12.5 px high | Try 12 to 13 px at weight 500–600 and check system font rendering at small sizes. |
| Node details | Latin glyphs about 6 to 7.5 px high | Try 9 to 10 px at weight 500. Capitalize protocol names and align with the main line. |
| Headings, notes and latency | Gray headings around 9 px and values 7 to 9 px | Try 10 to 11 px and tabular numerals. Include ms for results and explicit words for timeouts. |
| Surfaces | Canvas #000000, groups #191919, sidebar #1C1C1D, header #1F1F1F | Use neutral dark layers, 8 px group corners, straight interior rows and 0.5 to 1 px dividers. Keep shadows subtle. |
| Interaction | Selection #0B84FF, navigation icons near #009DFF, switch #2573BD, toolbar near #808080 | Distinguish selection, actions and secondary tools. Check readability on low-contrast backgrounds. |
| Text and status | Primary #FFFFFF, summaries near #D2D2D2, dividers near #303030, latency near #469D61 and timeout near #D6594A | Adjust small labels and icons for contrast. Antialiasing affects sampled colors. |

The visual guide records the final type scale and colors.

## 3. Mobile references

The main content starts near source y 338. White groups leave about 59 px on each side, or 0.41 rows. The first group usually starts at y 389, about 0.36 rows below the title. The floating navigation starts near y 2540 in the same order as the desktop sidebar.

| Image | Structure in source pixels | Relevant behavior |
| --- | --- | --- |
| 4 · Add node | Type at y 389–530, nine parameter rows at y 633–1915 and two scan/import rows at y 2126–2409 | Subscription is selected. An empty required URL dims Save. UDP forwarding, insecure connections and TCP Fast Open use defaults. Other fields are the maximum, user agent, a masked password up to 128 characters, filter and remark. The user supplies the node source. |
| 5 · Profiles | Five rows at x 59–1220, y 389–1100. Local file at y 1271–1413. | The same five actions and file markers as image 2 support a common model for default, active and details. |
| 6 · Profile download | Dialog at x 175–1104, y 698–1250, about 73% of the screen width and 3.9 rows high | There is one URL field, Cancel and Download. The keyboard is visible. Focus the field when opening on desktop. Enter submits and Esc cancels. Import is the likely entry point, though the trigger is unseen. |
| 7 · Settings | Three permission rows at y 447–874, four update rows at y 1045–1613 and other items from y 1784 | Permissions include location, notifications and clipboard. Updates cover profiles, modules, subscriptions and GeoLite2. Other options include VPN reminders, gentle policy, rotation, third-party keyboards and route exclusion. Keep desktop-relevant items only. |
| 8 · Global routing | Fallback at y 389–530, four modes at y 727–1297 and two settings at y 1467–1751 | Fallback has its own switch. Rule, Proxy, Direct and Scenario are exclusive choices. Each row includes a title and description. A check identifies the selected mode. Groups and scenarios open subpages. Fallback tries another available node. Its order is unknown. |
| 9 · Data | Apple TV at y 430–571, three log rows at y 809–1235, five node rows at y 1406–2118 and statistics at y 2289–2430 | Logs include auto-delete, proxy and DNS. Nodes include overwrite, automatic renaming, import, export and delete all. Statistics has one entry point. Apple TV supports local device transfer. The desktop scope needs its own decision because there is no desktop Data image. |

## 4. Objects, commands and state

- **Connection.** The top row combines a name and switch. Choosing a target while disconnected changes only the target. While connected, verify the new selection before switching and keep a working connection on failure. Offer Add when there is no target. Closing a dialog leaves the connection unchanged.
- **Subscriptions and nodes.** Preserve source boundaries. Use the row to select and the information icon for details. Validate updates before replacing the list. A refresh keeps previous data on failure. Latency tests run separately. Use fictional sample addresses.
- **Profiles.** Keep default and active markers independent. Add a successful import to the list and require explicit activation. Confirm a restore and allow cancellation.
- **Routing.** Rule follows the active profile. Proxy routes via the selected node. Direct bypasses the proxy. Scenario resolves the applicable policy. Show the current result. Distinguish Direct from turning the connection off.
- **Testing.** A connectivity test updates latency or timeout. A rule test predicts the destination and matching rule. Diagnostics describe faults. Each action keeps the selected target intact.
- **Data.** Separate proxy and DNS logs from retention preferences. Keep the root view compact. Open charts and log contents on subpages. Explain conflicts during import, confirm deletion and identify exported fields and restore limits.
- **Settings.** Summarize confirmed preferences at the right. Open subpages when an option needs more detail. Keep schedules separate by update source. Identify unavailable or simulated actions clearly.

Adding a subscription needs a subscription URL and optional parameters. A profile download accepts a profile URL. Node import in Data is a bulk operation. Each path can share a field component while keeping its own title, validation and destination.

Static evidence leaves several questions open, including the scan and add menus, the toolbar commands, whether the circled T switches methods, update and fallback algorithms, timeout thresholds, profile syntax, scenario triggers, conflict handling, desktop Data layout, light colors, tray actions and keyboard shortcuts. Record new behaviors separately in the feature definition.

## 5. Design changes

| Measurement at 996 × 662 | Earlier browser design | Reference equivalent |
| --- | ---: | ---: |
| Sidebar width | 186 | 246 |
| Title region height | 76 | 67 |
| Navigation row height | 46 | About 28 |
| Connection controls height | 186 | 113.5 |
| First node y | 379 | 269 |
| Node row height | 59 | 37.75 |
| Complete node rows | 4 | 10 |

1. Start with four compact sidebar items, a centered title, three controls, the toolbar and grouped nodes. Moving the list up roughly 110 px and saving about 21 px per row accounts for the increase in visible nodes. A narrower sidebar would not improve vertical capacity. Keep large illustrations off Home.
2. Model routing, fallback, subscription updates, test methods, profiles and data independently. Reuse the same value summaries, chevrons, information icons, switches, check marks and section headings.
3. Offer search, sorting and favorites on demand through the toolbar or menu. Preserve keyboard access and visible focus. Small icons can still have individual hit areas around 24 to 30 px.

## 6. Desktop checks

- At 996 × 662 and 100% browser zoom, load at least 12 nodes. The first row should start near y 269 within 8 px. A row should be about 38 px high and ten complete rows should fit. Count native window chrome once.
- Home shows one connection switch, one routing summary and one main test action. Elide long names on one line. Keep protocols, latency and details aligned. Opening details leaves the connection unchanged.
- The original reference groups five profile actions. File rows fit a default dot, active check mark and details. Activating another file can leave the original default in place. The reference Settings screen fits Language, five Advanced items and six Tunnel items. The desktop feature baseline limits which items ship.
- Keep the title and navigation accessible while scrolling. Shrink the middle text column first and protect both icon columns and the result. Theme changes preserve row density.
- Changing fallback leaves the selected routing mode intact. Testing keeps the selected node. A profile download leaves subscriptions unchanged. Cancel, Close and information actions must never trigger destructive operations.
