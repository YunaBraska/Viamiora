# Meeting journey

Viamiora is currently a local macOS app for HTTPS Mividas meeting portals. The portal address is chosen by the user. The [platform plan](platform-delivery.md) covers other operating systems and releases.

## Sign in

| Decision | Current behavior |
| --- | --- |
| Portal address | The user enters an HTTPS URL. Viamiora never guesses a host from an email address and sends credentials to it. |
| Authentication | The portal's CSRF-protected sign-in form starts an app-owned session. Other login flows have a system-browser fallback. |
| Saved accounts | Each portal and username pair has its own Keychain item. Startup and background refresh stay silent. If autofill cannot read the password, choose **Sign in with Keychain** to let macOS request access. Switching accounts can also request access. Cancel to enter the password manually. |
| Session | Sign-in waits up to five seconds for pending autofill. A system prompt has its own lifetime. Cookies stay in memory and are shared with the embedded meeting view only for the signed-in origin. |
| TLS | Qt keeps certificate and hostname verification enabled. On macOS, the app adds the system CA bundle to Qt's trust configuration. An untrusted certificate blocks sign-in. |

## Screens

| Screen | Current behavior |
| --- | --- |
| Overview | One chronological list combines portal meetings and recognized Calendar calls. Search and a day filter narrow the list. “Scheduled now” means the booked time has started, not that someone has joined. |
| Meeting details | The main content area shows time, description, invitees, role-specific links and PINs, copy and join actions, and calendar export. Missing portal data has a browser fallback. |
| New meeting | A single page has title, date, time, busy-time feedback, generated PINs, and removable participant and moderator addresses. The default is the next half-hour boundary for one hour. Calendar access can suggest a free daytime hour. |
| Rooms | Named HTTPS room links are saved independently of the current portal. URLs containing credentials are rejected. |
| Settings and About | The active account, portal URL, account switching, Calendar and Contacts access, appearance, version, and external dependencies are available without mixing them into scheduling. About is also available before sign-in. |

Contacts suggestions come from macOS Contacts after permission or from at most 500 manually entered addresses retained for at most one year. System contacts are never copied into that cache.

## Meeting data

- Portal lists and details come from `GET /api/v1/meeting/upcoming/`, dated `GET /api/v1/meeting/`, and `GET /api/v1/meeting/{id}/`. PINs stay strings to preserve leading zeroes. Explicit error responses and mismatched meeting IDs never supply links or permissions.
- Calendar export uses the selected upcoming or past meeting. The file links to the portal and excludes join links and PINs.
- Lists load up to five pages of 100 meetings. Viamiora keeps the original portal and date range, validates each offset and updates the overview once. An invalid or failed page keeps the previous results. A notice points to the portal when the page limit is reached.
- EventKit events appear in the overview only when their URL, location, or notes contain a recognized meeting link. Other events still count as busy time. Calendar details are read-only. [EventKit participant status cannot send an RSVP](https://developer.apple.com/documentation/eventkit/ekparticipant/participantstatus), so Viamiora shows no fake Accept or Decline action.
- Portal and Calendar records merge only when a link or room identity and time match. An ambiguous match stays as two records. The person symbol means the portal confirms edit rights. It does not prove who created the meeting.
- Apple Calendar does not expose its visible-calendar selection through EventKit. The macOS build reads the undocumented `DisabledCalendars` preference to hide unchecked calendars in the overview. This still needs a live comparison against Apple Calendar's sidebar. Hidden events continue to block free-time suggestions.

| Passive request | Limit |
| --- | --- |
| Upcoming portal meetings | At least 5–7 minutes while active, 15 minutes while inactive, with longer waits after errors and `Retry-After`. |
| Earlier portal weeks | Ten-minute in-memory cache, bounded to eight weeks. |
| Calendar events | Normally 8–12 minutes between reads; visible-calendar selection checked after 4–6 minutes. |
| Branding | Repeated requests for the same origin coalesced for 10–12 minutes. |

User actions may request current data immediately. Unchanged lists keep their visible rows rather than rebuilding the view.

## Booking and invitations

Viamiora discovers meeting types once per session and submits the portal's booking form. A redirect to a known meeting never triggers invitations. Ambiguous bookings require exactly one new match in complete lists before and after submission. Otherwise, check the portal before retrying.

- **Invitations:** The app sends one batch per role and gives moderators priority for duplicate addresses. It verifies addresses and roles against the saved meeting. Removal requires a unique invitation ID, the exact address on the confirmation form and its absence afterward. An unreadable list leaves the result unconfirmed. These checks cannot confirm inbox delivery.
- **Rate limits:** A 429 or 503 stops the invitation sequence. The app delays passive meeting requests and honors `Retry-After`. It never automatically repeats a write.
- **Rescheduling:** For a nonrecurring meeting, Viamiora checks for the portal's Reschedule action, submits its form for a time on the same day, then reloads details to verify the result. A disagreement between portal and device time falls back to the portal. One synthetic meeting was moved in the app and verified live.
- **Links:** The overview and details reject conflicting or duplicate PINs. A guest link can be derived from a moderator link only for the matching portal detail page, with distinct role PINs and an unambiguous conference and moderator PIN. Otherwise the portal remains available.

The REST booking and update endpoints are deliberately unused for these operations. Live tests returned success but labeled these meetings “Via Outlook”, changing their portal behavior. [Mividas distinguishes portal and external booking sources](https://docs.mividas.com/?doc=documentation/mividas-meeting-portal/backend-admin/meetings). Viamiora did not contact Outlook. The local HTTPS fake covers the observed responses and changed forms; it is not an exact transcript of the live responses.

## Branding and video

Viamiora uses a valid same-origin logo and suitable accent from the video branding manifest when available. It can also read the portal's public login logo. Otherwise it uses local defaults. Remote portal CSS is not imported into the native UI.

Video runs in an embedded WebView with a system-browser fallback. A local macOS call reached camera preview and the guest waiting room. Microphone audio, host controls, and media continuity while the view is hidden remain unverified. Each other operating system needs its own installed-app media test.

## Verification boundary

The [local HTTPS journey](../../tests/PortalSessionTest.cpp) covers certificate rejection and trust, CSRF, wrong passwords, expired sessions, ambiguous bookings, invitation forms, duplicate recipients, malformed API data, rate limits, sign-out, and repeat sign-in. It does not prove compatibility with every portal deployment or a future HTML change. The [release gates](platform-delivery.md) track package, platform, translation, and media work before production claims.
