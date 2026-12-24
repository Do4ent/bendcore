/**
 * Panel "Dimension chain" (docs/assembly/TOLERANCE_CHAINS.md): the closing link is picked between two elements,
 * the chain is built through part dimensions and mates, tolerances and distribution laws are edited per link,
 * results of the maximum-minimum and probabilistic methods and the table for a drawing are shown.
 */

import React, { useEffect, useState } from 'react';
import type { ChainEvaluation, ChainLink, GeometryRef, ToleranceChain } from '../../wasm/bendcore_assembly_api.mjs';
import { useI18n } from '../app/i18n';
import { applyForm, chainForm, LAW_LAMBDA, lawOf } from './chain';
import type { ChainForm, LinkForm } from './chain';

export interface ChainPick {
  path: number[];
  kind: 'face' | 'edge';
  index: number;
  label: string;
}

export interface StoredChain {
  chain: ToleranceChain;
  evaluation: ChainEvaluation;
}

export interface ToleranceChainPanelProps {
  pick: ChainPick | null;
  /** Changes with every document edit: the chains are read again. */
  revision: unknown;
  onRead: () => Promise<StoredChain[]>;
  /** Builds the chain between a and b and stores it; resolves to its id, or null when it was refused. */
  onBuild: (a: GeometryRef, b: GeometryRef, empty: boolean) => Promise<string | null>;
  onEdit: (id: string, chain: ToleranceChain) => void;
  onRemove: (id: string) => void;
  onLink: (from: GeometryRef, to: GeometryRef) => Promise<ChainLink | null>;
  onExport: (id: string, format: 'csv' | 'svg' | 'dxf') => void;
}

const fixed = (v: number, digits = 4) => (Math.abs(v) < 0.5 * 10 ** -digits ? 0 : v).toFixed(digits);
const signed = (v: number) => (v > 5e-5 ? `+${fixed(v)}` : fixed(v));
const refOf = (p: ChainPick): GeometryRef => ({ path: p.path, kind: p.kind, index: p.index });

export const ToleranceChainPanel: React.FC<ToleranceChainPanelProps> = (props) => {
  const { pick, revision, onRead, onBuild, onEdit, onRemove, onLink, onExport } = props;
  const { t } = useI18n();
  const [chains, setChains] = useState<StoredChain[]>([]);
  const [selected, setSelected] = useState('');
  const [a, setA] = useState<ChainPick | null>(null);
  const [b, setB] = useState<ChainPick | null>(null);
  const [from, setFrom] = useState<ChainPick | null>(null);
  const [to, setTo] = useState<ChainPick | null>(null);
  const [form, setForm] = useState<ChainForm | null>(null);
  const [error, setError] = useState('');

  useEffect(() => {
    let live = true;
    onRead().then(
      (list) => live && setChains(list),
      (e: unknown) => live && setError((e as Error).message),
    );
    return () => {
      live = false;
    };
    // onRead is a new function on every render of the page.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [revision]);

  const stored = chains.find((c) => c.chain.id === selected) ?? null;
  const storedKey = stored ? JSON.stringify(stored.chain) : '';
  const [shownKey, setShownKey] = useState('');
  if (shownKey !== storedKey) {
    setShownKey(storedKey);
    setForm(stored ? chainForm(stored.chain) : null);
    setError('');
  }

  const element = (which: 'a' | 'b' | 'from' | 'to', value: ChainPick | null, set: (p: ChainPick | null) => void) => (
    <div className="as-field">
      <span>
        {t(`assembly.chain.${which}`)}: <span data-testid={`chain-${which}`}>{value?.label ?? '—'}</span>
      </span>
      <button type="button" data-testid={`chain-take-${which}`} disabled={!pick} onClick={() => set(pick)}>
        {t('assembly.chain.take')}
      </button>
    </div>
  );

  const build = (empty: boolean) => {
    if (!a || !b) return;
    void onBuild(refOf(a), refOf(b), empty).then((id) => id && setSelected(id));
  };

  const setLink = (i: number, patch: Partial<LinkForm>) =>
    setForm((f) => (f ? { ...f, links: f.links.map((l, k) => (k === i ? { ...l, ...patch } : l)) } : f));

  const save = (chain: ToleranceChain, current: ChainForm) => {
    const r = applyForm(chain, current);
    if ('badField' in r) {
      setError(t('assembly.chain.badNumber', { field: r.badField }));
      return;
    }
    setError('');
    onEdit(chain.id!, r.chain);
  };

  const addLink = () => {
    if (!stored || !form || !from || !to) return;
    const r = applyForm(stored.chain, form);
    const base = 'chain' in r ? r.chain : stored.chain;
    void onLink(refOf(from), refOf(to)).then((link) => {
      if (!link) return;
      const name = `${from.label} → ${to.label}`;
      onEdit(base.id!, { ...base, links: [...base.links, { ...link, name }] });
    });
  };

  const e = stored?.evaluation;
  return (
    <div className="as-panel" data-testid="chain-panel">
      <h3>{t('assembly.chain.title')}</h3>
      <p className="as-note">{t('assembly.chain.hint')}</p>
      <label className="as-field">
        <span>{t('assembly.chain.existing')}</span>
        <select data-testid="chain-record" value={stored ? selected : ''} onChange={(ev) => setSelected(ev.target.value)}>
          <option value="">{t('assembly.chain.new')}</option>
          {chains.map((c) => (
            <option key={c.chain.id} value={c.chain.id}>
              {c.chain.name}
            </option>
          ))}
        </select>
      </label>
      {!stored && (
        <>
          {element('a', a, setA)}
          {element('b', b, setB)}
          <div className="as-actions">
            <button type="button" data-testid="chain-build" disabled={!a || !b} onClick={() => build(false)}>
              {t('assembly.chain.build')}
            </button>
            <button type="button" data-testid="chain-empty" disabled={!a || !b} onClick={() => build(true)}>
              {t('assembly.chain.manual')}
            </button>
          </div>
        </>
      )}
      {stored && form && e && (
        <div data-testid="chain-editor">
          <label className="as-field">
            <span>{t('assembly.chain.name')}</span>
            <input data-testid="chain-name" value={form.name} onChange={(ev) => setForm({ ...form, name: ev.target.value })} />
          </label>
          <p data-testid="chain-closing">{t('assembly.chain.closing', { value: fixed(e.nominal) })}</p>
          <label className="as-field">
            <span>{t('assembly.chain.risk')}</span>
            <input data-testid="chain-risk" value={form.risk} onChange={(ev) => setForm({ ...form, risk: ev.target.value })} />
          </label>
          <label className="as-field">
            <span>{t('assembly.chain.requiredUpper')}</span>
            <input data-testid="chain-required-upper" value={form.requiredUpper} onChange={(ev) => setForm({ ...form, requiredUpper: ev.target.value })} />
          </label>
          <label className="as-field">
            <span>{t('assembly.chain.requiredLower')}</span>
            <input data-testid="chain-required-lower" value={form.requiredLower} onChange={(ev) => setForm({ ...form, requiredLower: ev.target.value })} />
          </label>
          <ol data-testid="chain-links">
            {stored.chain.links.map((link, i) => {
              const f = form.links[i];
              const r = e.links[i];
              if (!f) return null;
              return (
                <li key={`${i}-${link.name}`} data-testid="chain-link">
                  <div>{link.name || (link.mate ? t('assembly.chain.mate', { n: link.mate }) : '')}</div>
                  {r && (
                    <div data-testid="chain-link-result">
                      {t(r.direction > 0 ? 'assembly.chain.increasing' : 'assembly.chain.decreasing')}, {fixed(r.nominal)}
                    </div>
                  )}
                  <select data-testid={`chain-kind-${i}`} aria-label={t('assembly.chain.tolerance')} value={f.kind} onChange={(ev) => setLink(i, { kind: ev.target.value as LinkForm['kind'] })}>
                    {(['none', 'class', 'limits', 'contact'] as const).map((k) => (
                      <option key={k} value={k}>
                        {t(`assembly.chain.kind.${k}`)}
                      </option>
                    ))}
                  </select>
                  {f.kind === 'class' && (
                    <input data-testid={`chain-class-${i}`} aria-label={t('assembly.chain.kind.class')} placeholder="H11" value={f.cls} onChange={(ev) => setLink(i, { cls: ev.target.value })} />
                  )}
                  {f.kind === 'limits' && (
                    <>
                      <input data-testid={`chain-upper-${i}`} aria-label={t('assembly.chain.upper')} placeholder={t('assembly.chain.upper')} value={f.upper} onChange={(ev) => setLink(i, { upper: ev.target.value })} />
                      <input data-testid={`chain-lower-${i}`} aria-label={t('assembly.chain.lower')} placeholder={t('assembly.chain.lower')} value={f.lower} onChange={(ev) => setLink(i, { lower: ev.target.value })} />
                    </>
                  )}
                  <select
                    data-testid={`chain-law-${i}`}
                    aria-label={t('assembly.chain.law')}
                    value={lawOf(Number(f.lambda))}
                    onChange={(ev) => ev.target.value !== 'custom' && setLink(i, { lambda: String(LAW_LAMBDA[ev.target.value as keyof typeof LAW_LAMBDA]) })}
                  >
                    {(['normal', 'triangular', 'uniform', 'custom'] as const).map((k) => (
                      <option key={k} value={k}>
                        {t(`assembly.chain.law.${k}`)}
                      </option>
                    ))}
                  </select>
                  <label>
                    λ <input data-testid={`chain-lambda-${i}`} value={f.lambda} onChange={(ev) => setLink(i, { lambda: ev.target.value })} />
                  </label>
                  <label>
                    α <input data-testid={`chain-alpha-${i}`} value={f.alpha} onChange={(ev) => setLink(i, { alpha: ev.target.value })} />
                  </label>
                  <button type="button" data-testid={`chain-remove-link-${i}`} onClick={() => onEdit(stored.chain.id!, { ...stored.chain, links: stored.chain.links.filter((_, k) => k !== i) })}>
                    {t('assembly.chain.removeLink')}
                  </button>
                </li>
              );
            })}
          </ol>
          <div className="as-actions">
            <button type="button" data-testid="chain-apply" onClick={() => save(stored.chain, form)}>
              {t('assembly.chain.apply')}
            </button>
            <button type="button" data-testid="chain-remove" onClick={() => onRemove(stored.chain.id!)}>
              {t('assembly.chain.remove')}
            </button>
          </div>
          {element('from', from, setFrom)}
          {element('to', to, setTo)}
          <div className="as-actions">
            <button type="button" data-testid="chain-add-link" disabled={!from || !to} onClick={addLink}>
              {t('assembly.chain.addLink')}
            </button>
          </div>
          {e.problems.length > 0 && (
            <ul className="as-bad" role="alert" data-testid="chain-problems">
              {e.problems.map((p, i) => (
                <li key={i}>
                  {p.link >= 0 ? `${t('assembly.chain.link', { n: p.link + 1 })}: ` : ''}
                  {t(`assembly.chain.problem.${p.code}`, { closure: fixed(e.closureError) })}
                  {p.detail ? ` (${p.detail})` : ''}
                </li>
              ))}
            </ul>
          )}
          {e.ok && e.maxMin && e.probabilistic && (
            <>
              <table className="as-table" data-testid="chain-results">
                <thead>
                  <tr>
                    <th>{t('assembly.chain.method')}</th>
                    <th>{t('assembly.chain.upper')}</th>
                    <th>{t('assembly.chain.lower')}</th>
                    <th>{t('assembly.chain.tolerance')}</th>
                  </tr>
                </thead>
                <tbody>
                  {([['maxMin', e.maxMin], ['probabilistic', e.probabilistic]] as const).map(([id, m]) => (
                    <tr key={id} data-testid={`chain-${id}`}>
                      <td>{t(`assembly.chain.${id}`)}</td>
                      <td>{signed(m.upper)}</td>
                      <td>{signed(m.lower)}</td>
                      <td>{fixed(m.tolerance)}</td>
                    </tr>
                  ))}
                </tbody>
              </table>
              {e.outPercent !== undefined && <p data-testid="chain-out">{t('assembly.chain.out', { value: fixed(e.outPercent, 3) })}</p>}
              <table className="as-table" data-testid="chain-shares">
                <thead>
                  <tr>
                    <th>№</th>
                    <th>{t('assembly.chain.maxMin')}, %</th>
                    <th>{t('assembly.chain.probabilistic')}, %</th>
                  </tr>
                </thead>
                <tbody>
                  {e.links.map((l, i) => (
                    <tr key={i}>
                      <td>{i + 1}</td>
                      <td>{fixed(l.shareMaxMin, 1)}</td>
                      <td>{fixed(l.shareProbabilistic, 1)}</td>
                    </tr>
                  ))}
                </tbody>
              </table>
              <div className="as-actions">
                {(['csv', 'svg', 'dxf'] as const).map((format) => (
                  <button key={format} type="button" data-testid={`chain-export-${format}`} onClick={() => onExport(stored.chain.id!, format)}>
                    {t(`assembly.chain.export.${format}`)}
                  </button>
                ))}
              </div>
            </>
          )}
        </div>
      )}
      {error && (
        <p className="as-bad" role="alert" data-testid="chain-error">
          {error}
        </p>
      )}
    </div>
  );
};
