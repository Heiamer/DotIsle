package ui

import (
	"dotisle/settings/i18n"
	"fmt"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
)

type workflowEdit60 struct {
	timer   *goTimer
	prior   []wfStageDraft
	message string
	pending bool
}

func (a *App) openWorkflow60(timer *goTimer) {
	a.workflowEdit60 = workflowEdit60{}
	if timer != nil && timer.Workflow != nil {
		a.workflowEdit60.timer = timer
		a.workflowEdit60.prior = workflowUI.stages
		workflowUI.stages = make([]wfStageDraft, 0, len(timer.Workflow.Stages))
		for _, s := range timer.Workflow.Stages {
			workflowUI.stages = append(workflowUI.stages, wfStageDraft{s.Name, int((s.Seconds + 59) / 60)})
		}
	}
	focusDialog.kind = fdWorkflow60
}

func (a *App) closeWorkflow60() {
	if a.workflowEdit60.timer != nil {
		workflowUI.stages = a.workflowEdit60.prior
	}
	a.workflowEdit60 = workflowEdit60{}
	fdClose()
}

func (a *App) saveWorkflow60() {
	edit := &a.workflowEdit60
	stages, err := wfStagePayload(workflowUI.stages)
	if err != nil {
		edit.message = err.Error()
		return
	}
	if edit.timer == nil && workflowUI.templateID == "" {
		a.closeWorkflow60()
		return
	}
	cmd := "workflowTemplateSave"
	update := map[string]any{"name": workflowUI.templateName, "id": workflowUI.templateID, "stages": stages}
	if timer := edit.timer; timer != nil {
		cmd = "timerWorkflowEdit"
		for index, old := range timer.Workflow.Stages {
			if index < len(stages) && old.Name == workflowUI.stages[index].Name && int((old.Seconds+59)/60) == workflowUI.stages[index].Minutes {
				stages[index]["seconds"] = old.Seconds
			}
		}
		update = map[string]any{"id": timer.ID, "revision": timer.Revision, "stages": stages}
	}
	edit.pending = true
	finish := func(err error, reply map[string]any) {
		edit.pending = false
		if err != nil {
			edit.message = err.Error()
			return
		}
		if reply["success"] != true {
			edit.message = stateString(reply, tr(i18n.KeyUiWorkflow6097bead27), "message")
			return
		}
		a.closeWorkflow60()
	}
	if a.onRequest != nil {
		reply, err := a.requestIsland60(cmd, update)
		finish(err, reply)
		return
	}
	a.startAsync(func() {
		reply, err := a.requestIsland60(cmd, update)
		a.applyAsync(func() { finish(err, reply) })
	}, func(any) {
		edit.pending = false
		edit.message = tr(i18n.KeyUiWorkflow609328ba1b)
	})
}

func (a *App) workflowDialog60() {
	c := ui.Current()
	// TODO(mygo 1.0): c.Size() returns a ui.Reader[ui.Size] (.Get().Width, .Get().Height) in 1.0: read it with Get in a binding to follow it
	_sz := c.Size().Get()
	w, h := _sz.Width, _sz.Height
	width, height := min(w-24, 620), min(h-32, 580)
	edit := &a.workflowEdit60
	open := true
	a.dialogCard(&open, width, height, func(_ *Palette) {
		t := theme60(&a.Palette)
		title := tr(i18n.KeyUiWorkflow6018e0dda7)
		first := 0
		if edit.timer != nil {
			title = edit.timer.Name
			if !edit.timer.Finished {
				first = edit.timer.Workflow.StageIndex
				if edit.timer.Workflow.Waiting {
					first++
				}
			}
		} else if workflowUI.templateName != "" {
			title = workflowUI.templateName
		}
		heading60(title, 24, 22, 20, t.text, width-250)
		frozen := edit.pending
		stages := workflowUI.stages
		// TODO(mygo 1.0): .Width(width - 48) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Width(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		// TODO(mygo 1.0): .Height(height - 184) became an attribute of a style made once, as the view runs once: if it changes, give the attribute a signal or a function reading signals, s.Height(func() … {…}), or the style s.Dynamic(func() s.Attr {…})
		ui.ScrollView().Key("workflow-stage-list").Style(style.Position(style.Absolute), style.Left(24), style.Top(65), style.Width(width-48), style.Height(height-184)).Children(func() {
			ui.Box().Style(style.Width(style.Fill), style.Height(float32(len(stages))*54)).Children(func() {
				for i, stage := range stages {
					y := float32(i) * 54
					active := !frozen && i >= first
					Button60(&t, tr(i18n.KeyUiWorkflow607f09266e)+stage.Name, 0, y+3, width-262, 42, stage.Name, "", 3, active, func() { a.openStageDialog(i) }).Label(tr(i18n.KeyUiWorkflow607f09266e) + stage.Name)
					centered60(fmt.Sprintf(tr(i18n.KeyUiDashboardD78a80fc), stage.Minutes), width-253, y+3, 70, 42, 12, t.secondary, 400)
					Button60(&t, tr(i18n.KeyUiPersistentCard608a0c8397), width-181, y+8, 32, 32, "↑", "", 2, active && i > first, func() { _ = wfMoveStage(i, -1) }).Label(tr(i18n.KeyUiPersistentCard2bad1d6f) + stage.Name)
					Button60(&t, tr(i18n.KeyUiPersistentCard6005c46fa3), width-144, y+8, 32, 32, "↓", "", 2, active && i+1 < len(stages), func() { _ = wfMoveStage(i, 1) }).Label(tr(i18n.KeyUiPersistentCardE821c7b1) + stage.Name)
					Button60(&t, tr(i18n.KeyUiPagesFocusCe14638f), width-104, y+8, 50, 32, tr(i18n.KeyUiExtensions203755f56f), "", 2, active && len(stages) > max(wfStageMin, first+1), func() { _ = wfDeleteStage(i) }).Label(tr(i18n.KeyUiWorkflow607282a5c3) + stage.Name)
				}
			})
		})
		y := height - 104
		Button60(&t, tr(i18n.KeyUiPagesFocus46db497b), 24, y, 104, 32, tr(i18n.KeyUiPagesFocus46db497b), "add", 1, !frozen && len(stages) < wfStageMax, func() { a.openStageDialog(-1) })
		Button60(&t, tr(i18n.KeyUiPagesFocus212828a7), 138, y, 106, 32, tr(i18n.KeyUiWorkflow60B5ce73b9), "", 1, !frozen, func() { focusDialog.workflowReturn = fdWorkflow60; focusDialog.kind = fdModules })
		label60(edit.message, 24, height-53, 12, t.red, 400, width-235)
		if edit.timer == nil && workflowUI.templateID == "" {
			Button60(&t, tr(i18n.KeyUiWorkflow6069bc7c63), 255, y, 104, 32, tr(i18n.KeyUiPagesFocusFbfc58b5), "", 2, !frozen, a.openTemplateDialog)
		}
		Button60(&t, tr(i18n.KeyUiBackupPanel4d0b4688), width-190, height-60, 75, 36, tr(i18n.KeyUiBackupPanel4d0b4688), "", 1, !frozen, func() { open = false })
		Button60(&t, tr(i18n.KeyUiWorkflow60082fa60c), width-105, height-60, 81, 36, tr(i18n.KeyUiCalendarSyncFadf24db), "", 0, !frozen, a.saveWorkflow60).Label(tr(i18n.KeyUiWorkflow60082fa60c))
	})
	if !open && !edit.pending {
		a.closeWorkflow60()
	}
}
