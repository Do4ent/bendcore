// Buttons of the relations that fit a selection (docs/ui/SKETCH_EDITOR.md, "Взаимосвязи"): shared by the
// selection panel and the relations panel of the ribbon command "Добавить взаимосвязь". The test ids
// `constraint-<type>` are the same in both places (only one of them shows the buttons at a time).

import React from 'react';
import type { Translate } from '../../app/i18n';
import { Icon } from '../../icons';
import type { ConstraintProposal } from './sketchModel';
import { constraintCaption } from './sketchLabels';
import { constraintIcon } from './sketchRibbon';

export interface ConstraintProposalsProps {
  t: Translate;
  proposals: ConstraintProposal[];
  onApply(p: ConstraintProposal): void;
}

const ConstraintProposals: React.FC<ConstraintProposalsProps> = ({ t, proposals, onApply }) => (
  <>
    {proposals.map((p) => (
      <button type="button" key={p.caption ?? p.type} data-testid={`constraint-${p.caption ?? p.type}`} onClick={() => onApply(p)}>
        <Icon name={constraintIcon(p.type)} size={16} />
        {constraintCaption(t, p.caption ?? p.type)}
      </button>
    ))}
  </>
);

export default ConstraintProposals;
