import React from 'react';
import type { ToolDef } from './toolTypes';

export const selectTool: ToolDef = {
  id: 'select',
  icon: 'select',
  options: ({ t }) => (
    <p className="dr-muted">
      {t('drawing.help.select')} {t('drawing.help.drag')}
    </p>
  ),
};
