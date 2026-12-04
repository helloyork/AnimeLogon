// The client of the language server: `alc lsp`, which hands its stdin and stdout to the language
// server of the AnimeLogon installed on the machine (parser lsp). The documents of AnimeLogon projects
// are told to it as they are opened, typed into and closed; it answers with problems as you type
// (every one it finds, not only the first), completion, descriptions on hover, how a function is
// called, quick fixes, definitions, references and renaming of what a component declares across its
// files, formatting and an outline, which become VS Code's own.
//
// A parser without a language server (AnimeLogon 1.1.0's) makes `alc lsp` say so and end with 3:
// start() then says why, and the extension checks on save with `alc check` as before.
import { ChildProcess, spawn } from 'child_process';
import * as vscode from 'vscode';
import { frame, servesFile, unframe } from './lspwire';

interface Pending {
  resolve: (result: any) => void;
  reject: (error: Error) => void;
}

const severities = [
  vscode.DiagnosticSeverity.Error,
  vscode.DiagnosticSeverity.Warning,
  vscode.DiagnosticSeverity.Information,
  vscode.DiagnosticSeverity.Hint,
];

function rangeOf(r: any): vscode.Range {
  return new vscode.Range(r.start.line, r.start.character, r.end.line, r.end.character);
}

function markdown(value: string | undefined): vscode.MarkdownString | undefined {
  return value ? new vscode.MarkdownString(value) : undefined;
}

// A problem by its file, where it starts and what it says.
function problemKey(uri: string, range: vscode.Range, message: string): string {
  return `${uri}|${range.start.line}:${range.start.character}|${message}`;
}

// The protocol numbers its kinds from 1; VS Code's enums from 0, in the same order.
function symbolOf(s: any): vscode.DocumentSymbol {
  const symbol = new vscode.DocumentSymbol(s.name, s.detail ?? '', (s.kind - 1) as vscode.SymbolKind, rangeOf(s.range), rangeOf(s.selectionRange));
  symbol.children = (s.children ?? []).map(symbolOf);
  return symbol;
}

export class LanguageClient implements vscode.Disposable {
  private child?: ChildProcess;
  private buffer: Buffer = Buffer.alloc(0);
  private nextId = 1;
  private readonly pending = new Map<number, Pending>();
  private readonly problems: vscode.DiagnosticCollection;
  private readonly registrations: vscode.Disposable[] = [];
  // Each problem as the server sent it, by where it is and what it says: a quick fix is asked with
  // the server's own diagnostic, its code and data, which VS Code's diagnostics do not carry back.
  private readonly sent = new Map<string, any>();
  private stderr = '';
  private running = false;

  /** `onEnd` is told when the server ends without being asked to (a crash, alc replaced). */
  constructor(
    private readonly program: string,
    private readonly env: NodeJS.ProcessEnv,
    private readonly output: vscode.OutputChannel,
    private readonly onEnd: (why: string) => void,
  ) {
    this.problems = vscode.languages.createDiagnosticCollection('animelogon-lsp');
  }

  get isRunning(): boolean {
    return this.running;
  }

  /** Whether the server looks after `doc`'s problems (so a check on save is not needed for it). */
  serves(doc: vscode.TextDocument): boolean {
    return this.running && doc.uri.scheme === 'file' && servesFile(doc.uri.fsPath, doc.languageId);
  }

  /** Starts the server. Undefined when it runs; otherwise why it does not (alc's own words). */
  async start(): Promise<string | undefined> {
    const child = spawn(this.program, ['lsp'], { env: this.env, stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true });
    this.child = child;
    const ended = new Promise<string>((resolve) => {
      child.on('error', (e) => resolve(`${this.program} could not be started: ${e.message}`));
      child.on('exit', (code) => resolve(this.stderr.trim() || `alc lsp ended (${code})`));
    });
    child.stdout!.on('data', (bytes: Buffer) => this.receive(bytes));
    child.stderr!.on('data', (bytes: Buffer) => {
      const text = bytes.toString('utf8');
      this.stderr += text;
      this.output.append(text);
    });
    const initialized = this.request('initialize', {
      processId: process.pid,
      clientInfo: { name: 'AnimeLogon Components for VS Code' },
      rootUri: null,
      capabilities: {
        textDocument: {
          publishDiagnostics: {},
          completion: { completionItem: { snippetSupport: true } },
          hover: {},
          signatureHelp: {},
          codeAction: { codeActionLiteralSupport: { codeActionKind: { valueSet: ['quickfix'] } } },
          definition: {},
          references: {},
          rename: { prepareSupport: true },
          formatting: {},
          documentSymbol: { hierarchicalDocumentSymbolSupport: true },
        },
      },
    });
    const first = await Promise.race([initialized.then((r) => ({ r })), ended.then((why) => ({ why }))]);
    if ('why' in first) {
      this.child = undefined;
      return first.why;
    }
    this.running = true;
    void ended.then((why) => this.ended(why));
    this.notify('initialized', {});
    const info = first.r?.serverInfo;
    if (info) this.output.appendLine(`Language server: ${info.name} ${info.version ?? ''}`.trim());
    this.registerProviders(first.r?.capabilities ?? {});
    for (const doc of vscode.workspace.textDocuments) this.opened(doc);
    return undefined;
  }

  private registerProviders(capabilities: any): void {
    const selector: vscode.DocumentSelector = [{ scheme: 'file', language: 'animelogon-component' }, { scheme: 'file', pattern: '**/*.alc' }];
    const position = (doc: vscode.TextDocument, at: vscode.Position) => ({
      textDocument: { uri: doc.uri.toString() },
      position: { line: at.line, character: at.character },
    });
    const triggers: string[] = capabilities.completionProvider?.triggerCharacters ?? [];
    this.registrations.push(
      vscode.workspace.onDidOpenTextDocument((d) => this.opened(d)),
      vscode.workspace.onDidChangeTextDocument((e) => {
        if (!this.serves(e.document) || e.contentChanges.length === 0) return;
        this.notify('textDocument/didChange', {
          textDocument: { uri: e.document.uri.toString(), version: e.document.version },
          contentChanges: [{ text: e.document.getText() }],
        });
      }),
      vscode.workspace.onDidSaveTextDocument((d) => {
        if (this.serves(d)) this.notify('textDocument/didSave', { textDocument: { uri: d.uri.toString() } });
      }),
      vscode.workspace.onDidCloseTextDocument((d) => {
        if (this.serves(d)) this.notify('textDocument/didClose', { textDocument: { uri: d.uri.toString() } });
      }),
      vscode.languages.registerCompletionItemProvider(
        selector,
        {
          provideCompletionItems: async (doc, at, _token, context) => {
            const result = await this.request('textDocument/completion', {
              ...position(doc, at),
              context: { triggerKind: context.triggerKind + 1, triggerCharacter: context.triggerCharacter },
            }).catch(() => null);
            const items: any[] = Array.isArray(result) ? result : result?.items ?? [];
            return items.map((i) => {
              const item = new vscode.CompletionItem(i.label, ((i.kind ?? 1) - 1) as vscode.CompletionItemKind);
              item.detail = i.detail;
              item.documentation = markdown(i.documentation?.value);
              item.sortText = i.sortText;
              if (i.textEdit) {
                item.range = rangeOf(i.textEdit.range);
                // A snippet puts the cursor where its $1 is: between an attribute's quotes.
                item.insertText = i.insertTextFormat === 2 ? new vscode.SnippetString(i.textEdit.newText) : i.textEdit.newText;
              }
              // Such as asking again for an attribute's values once its name is in.
              if (i.command) item.command = { title: i.command.title ?? '', command: i.command.command, arguments: i.command.arguments };
              return item;
            });
          },
        },
        ...triggers,
      ),
      vscode.languages.registerSignatureHelpProvider(
        selector,
        {
          provideSignatureHelp: async (doc, at) => {
            const r = await this.request('textDocument/signatureHelp', position(doc, at)).catch(() => null);
            if (!r?.signatures?.length) return undefined;
            const help = new vscode.SignatureHelp();
            help.signatures = r.signatures.map((s: any) => {
              const signature = new vscode.SignatureInformation(s.label, markdown(s.documentation?.value));
              signature.parameters = (s.parameters ?? []).map((p: any) => new vscode.ParameterInformation(p.label));
              return signature;
            });
            help.activeSignature = r.activeSignature ?? 0;
            help.activeParameter = r.activeParameter ?? 0;
            return help;
          },
        },
        ...(capabilities.signatureHelpProvider?.triggerCharacters ?? []),
      ),
      vscode.languages.registerCodeActionsProvider(
        selector,
        {
          provideCodeActions: async (doc, range, context) => {
            // The server's own diagnostics among those the fixes are asked for.
            const ours = context.diagnostics
              .map((d) => ({ d, sent: this.sent.get(problemKey(doc.uri.toString(), d.range, d.message)) }))
              .filter((x) => x.sent?.code);
            if (ours.length === 0) return [];
            const r = await this.request('textDocument/codeAction', {
              textDocument: { uri: doc.uri.toString() },
              range: { start: { line: range.start.line, character: range.start.character }, end: { line: range.end.line, character: range.end.character } },
              context: { diagnostics: ours.map((x) => x.sent) },
            }).catch(() => null);
            return (Array.isArray(r) ? r : []).map((a: any) => {
              const action = new vscode.CodeAction(a.title, vscode.CodeActionKind.QuickFix);
              action.isPreferred = a.isPreferred === true;
              action.diagnostics = ours.filter((x) => (a.diagnostics ?? []).some((d: any) => d.message === x.d.message)).map((x) => x.d);
              const edit = new vscode.WorkspaceEdit();
              for (const [uri, edits] of Object.entries(a.edit?.changes ?? {}))
                for (const e of edits as any[]) edit.replace(vscode.Uri.parse(uri), rangeOf(e.range), e.newText);
              action.edit = edit;
              return action;
            });
          },
        },
        { providedCodeActionKinds: [vscode.CodeActionKind.QuickFix] },
      ),
      vscode.languages.registerHoverProvider(selector, {
        provideHover: async (doc, at) => {
          const h = await this.request('textDocument/hover', position(doc, at)).catch(() => null);
          if (!h?.contents?.value) return undefined;
          return new vscode.Hover(new vscode.MarkdownString(h.contents.value), h.range ? rangeOf(h.range) : undefined);
        },
      }),
      vscode.languages.registerDefinitionProvider(selector, {
        provideDefinition: async (doc, at) => {
          const r = await this.request('textDocument/definition', position(doc, at)).catch(() => null);
          const list: any[] = !r ? [] : Array.isArray(r) ? r : [r];
          return list.map((l) => new vscode.Location(vscode.Uri.parse(l.uri), rangeOf(l.range)));
        },
      }),
      vscode.languages.registerDocumentSymbolProvider(selector, {
        provideDocumentSymbols: async (doc) => {
          const r = await this.request('textDocument/documentSymbol', { textDocument: { uri: doc.uri.toString() } }).catch(() => null);
          return Array.isArray(r) ? r.map(symbolOf) : [];
        },
      }),
    );
    // A setting's, a Feed module's or a Store key's id is found and renamed in the component's .alc
    // files and its Lua files alike.
    const named: vscode.DocumentSelector = [...(selector as vscode.DocumentFilter[]), { scheme: 'file', pattern: '**/lib/*.lua' }];
    if (capabilities.referencesProvider)
      this.registrations.push(
        vscode.languages.registerReferenceProvider(named, {
          provideReferences: async (doc, at, context) => {
            const r = await this.request('textDocument/references', {
              ...position(doc, at),
              context: { includeDeclaration: context.includeDeclaration },
            }).catch(() => null);
            return (Array.isArray(r) ? r : []).map((l: any) => new vscode.Location(vscode.Uri.parse(l.uri), rangeOf(l.range)));
          },
        }),
      );
    if (capabilities.renameProvider)
      this.registrations.push(
        vscode.languages.registerRenameProvider(named, {
          prepareRename: async (doc, at) => {
            const r = await this.request('textDocument/prepareRename', position(doc, at)).catch(() => null);
            if (!r) throw new Error("Only the id of a setting, a Feed module or a Store key is renamed here.");
            return r.range ? { range: rangeOf(r.range), placeholder: r.placeholder ?? doc.getText(rangeOf(r.range)) } : rangeOf(r);
          },
          provideRenameEdits: async (doc, at, newName) => {
            // A name that cannot be taken is refused with the server's own words.
            const r = await this.request('textDocument/rename', { ...position(doc, at), newName });
            const edit = new vscode.WorkspaceEdit();
            for (const [uri, edits] of Object.entries(r?.changes ?? {}))
              for (const e of edits as any[]) edit.replace(vscode.Uri.parse(uri), rangeOf(e.range), e.newText);
            return edit;
          },
        }),
      );
    if (capabilities.documentFormattingProvider)
      this.registrations.push(
        vscode.languages.registerDocumentFormattingEditProvider(selector, {
          provideDocumentFormattingEdits: async (doc, options) => {
            const r = await this.request('textDocument/formatting', {
              textDocument: { uri: doc.uri.toString() },
              options: { tabSize: options.tabSize, insertSpaces: options.insertSpaces },
            }).catch(() => null);
            return (Array.isArray(r) ? r : []).map((e: any) => vscode.TextEdit.replace(rangeOf(e.range), e.newText));
          },
        }),
      );
  }

  private opened(doc: vscode.TextDocument): void {
    if (!this.serves(doc)) return;
    this.notify('textDocument/didOpen', {
      textDocument: { uri: doc.uri.toString(), languageId: doc.languageId, version: doc.version, text: doc.getText() },
    });
  }

  private receive(bytes: Buffer): void {
    const { messages, rest, bad } = unframe(Buffer.concat([this.buffer, bytes]));
    this.buffer = rest;
    for (const m of messages) this.handle(m as any);
    if (bad) {
      this.output.appendLine('The language server sent what is not a message; it is stopped.');
      this.child?.kill();
    }
  }

  private handle(m: any): void {
    if (m.id !== undefined && (m.result !== undefined || m.error !== undefined) && m.method === undefined) {
      const p = this.pending.get(m.id);
      this.pending.delete(m.id);
      if (!p) return;
      if (m.error) p.reject(new Error(m.error.message));
      else p.resolve(m.result);
      return;
    }
    if (m.method === 'textDocument/publishDiagnostics') {
      const uri = vscode.Uri.parse(m.params.uri);
      const key = uri.toString();
      for (const k of [...this.sent.keys()]) if (k.startsWith(key + '|')) this.sent.delete(k);
      this.problems.set(
        uri,
        (m.params.diagnostics ?? []).map((d: any) => {
          const diagnostic = new vscode.Diagnostic(rangeOf(d.range), d.message, severities[(d.severity ?? 1) - 1] ?? vscode.DiagnosticSeverity.Error);
          diagnostic.source = d.source ?? 'AnimeLogon';
          if (d.code) diagnostic.code = d.code;
          this.sent.set(problemKey(key, diagnostic.range, d.message), d);
          return diagnostic;
        }),
      );
    }
  }

  private send(message: unknown): void {
    this.child?.stdin?.write(frame(message));
  }

  private request(method: string, params: unknown): Promise<any> {
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      if (!this.child) return reject(new Error('the language server is not running'));
      this.pending.set(id, { resolve, reject });
      this.send({ jsonrpc: '2.0', id, method, params });
    });
  }

  private notify(method: string, params: unknown): void {
    this.send({ jsonrpc: '2.0', method, params });
  }

  private ended(why: string): void {
    const asked = !this.running;
    this.running = false;
    for (const [, p] of this.pending) p.reject(new Error('the language server ended'));
    this.pending.clear();
    this.clear();
    if (!asked) this.onEnd(why);
  }

  private clear(): void {
    for (const r of this.registrations) r.dispose();
    this.registrations.length = 0;
    this.problems.clear();
    this.sent.clear();
  }

  /** Asks the server to end, and ends it if it does not within a few seconds. */
  async stop(): Promise<void> {
    const child = this.child;
    if (!child) return;
    this.running = false;
    this.clear();
    const gone = new Promise<void>((resolve) => child.once('exit', () => resolve()));
    try {
      await Promise.race([this.request('shutdown', null), new Promise((r) => setTimeout(r, 2000))]);
      this.notify('exit', null);
    } catch {
      // Ended already.
    }
    await Promise.race([gone, new Promise((r) => setTimeout(r, 3000))]);
    if (child.exitCode === null) child.kill();
    this.child = undefined;
  }

  dispose(): void {
    void this.stop();
    this.problems.dispose();
  }
}
