import type { CSSProperties, ReactNode } from 'react';

export function Panel({
  title,
  children,
  span = 4,
  tone = 'panel',
}: {
  title: string;
  children: ReactNode;
  span?: number;
  tone?: 'panel' | 'inset';
}) {
  return (
    <section
      className={`panel panel-${tone}`}
      style={{ '--span': span } as CSSProperties}
    >
      <h2 className="panel-title">{title}</h2>
      <div className="panel-body">{children}</div>
    </section>
  );
}
