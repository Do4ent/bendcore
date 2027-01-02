/**
 * Fields of the Frame node that the generic form cannot give (docs/modeling/FRAMES.md): the choice of the
 * standard and the size from the library of profiles, the groups of segments with their own profile and the
 * joints of two segments. The values are written to the options "standard", "designation", "groups" and
 * "joints" of the node.
 */

import React from 'react';
import type { FrameProfileLibrary } from '../../wasm/bendcore_modeling_api.mjs';
import type { FeatureForm } from './featureForm';
import { JOINT_TYPES, designationsOf, frameFormProblems, parseGroups, parseJoints, serializeGroups, serializeJoints } from './frameForm';
import type { FrameGroupForm, FrameJointForm } from './frameForm';
import { useI18n } from '../app/i18n';
import type { MessageKey } from '../app/i18n';

export interface FrameFieldsProps {
  form: FeatureForm;
  library: FrameProfileLibrary | null;
  anchors: readonly string[];
  onChange(form: FeatureForm): void;
}

const FrameFields: React.FC<FrameFieldsProps> = ({ form, library, anchors, onChange }) => {
  const { t } = useI18n();
  const opt = (name: string) => form.options[name] ?? '';
  const set = (name: string, value: string) => onChange({ ...form, options: { ...form.options, [name]: value } });
  const standards = library?.standards ?? [];
  const groups = parseGroups(opt('groups'));
  const joints = parseJoints(opt('joints'));
  const setGroups = (next: FrameGroupForm[]) => set('groups', serializeGroups(next));
  const setJoints = (next: FrameJointForm[]) => set('joints', serializeJoints(next));
  const editGroup = (i: number, patch: Partial<FrameGroupForm>) => setGroups(groups.map((g, k) => (k === i ? { ...g, ...patch } : g)));
  const editJoint = (i: number, patch: Partial<FrameJointForm>) => setJoints(joints.map((j, k) => (k === i ? { ...j, ...patch } : j)));
  const problems = frameFormProblems(groups, joints);
  const sizes = (standard: string) => designationsOf(library, standard);
  const unverified = standards.find((s) => s.id === opt('standard') && !s.verified);

  return (
    <>
      <fieldset className="pm-group" data-testid="frame-profile">
        <legend>{t('frame.profile')}</legend>
        <label className="pm-field">
          <span>{t('part.option.Frame.standard')}</span>
          <select
            value={opt('standard')}
            data-testid="option-standard"
            onChange={(e) => {
              const first = sizes(e.target.value)[0] ?? '';
              onChange({ ...form, options: { ...form.options, standard: e.target.value, designation: first } });
            }}
          >
            {!standards.some((s) => s.id === opt('standard')) && <option value={opt('standard')}>{opt('standard')}</option>}
            {standards.map((s) => (
              <option key={s.id} value={s.id}>
                {s.id} - {s.title}
              </option>
            ))}
          </select>
        </label>
        <label className="pm-field">
          <span>{t('part.option.Frame.designation')}</span>
          <select value={opt('designation')} data-testid="option-designation" onChange={(e) => set('designation', e.target.value)}>
            {!sizes(opt('standard')).includes(opt('designation')) && <option value={opt('designation')}>{opt('designation')}</option>}
            {sizes(opt('standard')).map((d) => (
              <option key={d} value={d}>
                {d}
              </option>
            ))}
          </select>
        </label>
        {unverified && (
          <p className="pm-hint" data-testid="frame-unverified">
            {t('frame.unverified')}
          </p>
        )}
      </fieldset>

      <fieldset className="pm-group" data-testid="frame-groups">
        <legend>{t('frame.groups')}</legend>
        <p className="pm-hint">{t('frame.groupsHint')}</p>
        {groups.map((g, i) => (
          <div className="pm-slot" key={i} data-testid={`frame-group-${i}`}>
            <label className="pm-field">
              <span>{t('frame.group.name')}</span>
              <input value={g.name} data-testid={`frame-group-name-${i}`} onChange={(e) => editGroup(i, { name: e.target.value })} />
            </label>
            <label className="pm-field">
              <span>{t('frame.group.segments')}</span>
              <input value={g.segments} data-testid={`frame-group-segments-${i}`} onChange={(e) => editGroup(i, { segments: e.target.value })} />
            </label>
            <label className="pm-field">
              <span>{t('part.option.Frame.standard')}</span>
              <select
                value={g.standard}
                data-testid={`frame-group-standard-${i}`}
                onChange={(e) => editGroup(i, { standard: e.target.value, designation: sizes(e.target.value)[0] ?? '' })}
              >
                <option value="">{t('frame.group.inherit')}</option>
                {standards.map((s) => (
                  <option key={s.id} value={s.id}>
                    {s.id}
                  </option>
                ))}
              </select>
            </label>
            <label className="pm-field">
              <span>{t('part.option.Frame.designation')}</span>
              <select
                value={g.designation}
                disabled={!g.standard}
                data-testid={`frame-group-designation-${i}`}
                onChange={(e) => editGroup(i, { designation: e.target.value })}
              >
                <option value="">{t('frame.group.inherit')}</option>
                {sizes(g.standard).map((d) => (
                  <option key={d} value={d}>
                    {d}
                  </option>
                ))}
              </select>
            </label>
            <label className="pm-field">
              <span>{t('part.param.Frame.rotation')}</span>
              <input value={g.rotation} data-testid={`frame-group-rotation-${i}`} onChange={(e) => editGroup(i, { rotation: e.target.value })} />
            </label>
            <label className="pm-field">
              <span>{t('part.option.Frame.anchor')}</span>
              <select value={g.anchor} data-testid={`frame-group-anchor-${i}`} onChange={(e) => editGroup(i, { anchor: e.target.value })}>
                <option value="">{t('frame.group.inherit')}</option>
                {anchors.map((a) => (
                  <option key={a} value={a}>
                    {t(`part.value.Frame.${a}` as MessageKey)}
                  </option>
                ))}
              </select>
            </label>
            <label className="pm-field">
              <span>{t('part.option.Frame.mirror')}</span>
              <input type="checkbox" checked={g.mirror} data-testid={`frame-group-mirror-${i}`} onChange={(e) => editGroup(i, { mirror: e.target.checked })} />
            </label>
            <button type="button" data-testid={`frame-group-remove-${i}`} onClick={() => setGroups(groups.filter((_, k) => k !== i))}>
              {t('frame.remove')}
            </button>
          </div>
        ))}
        <button
          type="button"
          data-testid="frame-group-add"
          onClick={() => setGroups([...groups, { name: `G${groups.length + 1}`, segments: '', standard: '', designation: '', rotation: '', anchor: '', mirror: false }])}
        >
          {t('frame.group.add')}
        </button>
      </fieldset>

      <fieldset className="pm-group" data-testid="frame-joints">
        <legend>{t('frame.joints')}</legend>
        <p className="pm-hint">{t('frame.jointsHint')}</p>
        {joints.map((j, i) => (
          <div className="pm-slot" key={i} data-testid={`frame-joint-${i}`}>
            <label className="pm-field">
              <span>{t('frame.joint.a')}</span>
              <input value={j.a} data-testid={`frame-joint-a-${i}`} onChange={(e) => editJoint(i, { a: e.target.value })} />
            </label>
            <label className="pm-field">
              <span>{t('frame.joint.b')}</span>
              <input value={j.b} data-testid={`frame-joint-b-${i}`} onChange={(e) => editJoint(i, { b: e.target.value })} />
            </label>
            <label className="pm-field">
              <span>{t('frame.joint.type')}</span>
              <select value={j.type} data-testid={`frame-joint-type-${i}`} onChange={(e) => editJoint(i, { type: e.target.value as FrameJointForm['type'] })}>
                {JOINT_TYPES.map((v) => (
                  <option key={v} value={v}>
                    {t(`part.value.Frame.${v}` as MessageKey)}
                  </option>
                ))}
              </select>
            </label>
            <label className="pm-field">
              <span>{t('frame.joint.continues')}</span>
              <input value={j.continues} data-testid={`frame-joint-continues-${i}`} onChange={(e) => editJoint(i, { continues: e.target.value })} />
            </label>
            <button type="button" data-testid={`frame-joint-remove-${i}`} onClick={() => setJoints(joints.filter((_, k) => k !== i))}>
              {t('frame.remove')}
            </button>
          </div>
        ))}
        <button type="button" data-testid="frame-joint-add" onClick={() => setJoints([...joints, { a: '', b: '', type: 'butt', continues: '' }])}>
          {t('frame.joint.add')}
        </button>
      </fieldset>
      {problems.length > 0 && (
        <p role="alert" className="pm-error" data-testid="frame-problems">
          {t('frame.problems', { count: String(problems.length) })}
        </p>
      )}
    </>
  );
};

export default FrameFields;
