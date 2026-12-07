// What Fluent's set does not have. Windows' shield for "this asks for administrator approval".
export function UacShield({ className }: { className?: string }) {
  return (
    <svg viewBox="0 0 16 16" width="14" height="14" aria-hidden="true" className={className} style={{ flex: 'none' }}>
      <path d="M8 1 2.5 3.2v4.3C2.5 11 4.8 13.6 8 15c3.2-1.4 5.5-4 5.5-7.5V3.2z" fill="#4c8dff" />
      <path d="M8 1v7H2.5v-.5V3.2zM8 8h5.5c0 3.5-2.3 6.1-5.5 7.5z" fill="#f5c542" />
    </svg>
  );
}

// A wall of pictures of different heights in columns, drawn as Fluent's 16 px grid is.
export function WallIcon() {
  return (
    <svg viewBox="0 0 16 16" width="16" height="16" aria-hidden="true" fill="none" stroke="currentColor">
      <rect x="2.5" y="2.5" width="4.5" height="6.5" rx="1" />
      <rect x="2.5" y="11" width="4.5" height="2.5" rx="1" />
      <rect x="9" y="2.5" width="4.5" height="2.5" rx="1" />
      <rect x="9" y="7" width="4.5" height="6.5" rx="1" />
    </svg>
  );
}
