THIS IS THE LINK TO THE VIDEO 
https://youtu.be/FL0-4QR_t1g

# minishell
this is the description of our project which is a mini shell in c 


# Mini Shell

A lightweight command-line shell written in C for Linux.

## Features

- Interactive command prompt using `getline()`
- Command tokenization with single quotes, double quotes, and escapes
- Built-in commands: `cd`, `pwd`, `export`, and `exit`
- External command execution with `fork()`, `execvp()`, and `waitpid()`
- Input and output redirection: `<`, `>`, and `>>`
- Pipelines using `|`
- Command chaining with `;`, `&&`, and `||`
- Background execution with `&`
- Basic environment-variable expansion: `$NAME`, `${NAME}`, and `$?`
- Background-process cleanup using `waitpid()` with `WNOHANG`

## Requirements

- Linux (Ubuntu recommended)
- GCC
- GNU Make

On Ubuntu, install the build tools with:

```bash
sudo apt update
sudo apt install build-essential
```

## Build

Open a terminal in the project directory and run:

```bash
make
```

This compiles `mini_shell.c` and creates the executable named `mini-shell`.

## Run

```bash
./mini-shell
```

Type `help` inside the shell to display the available built-in help, or type `exit` to quit.

## Examples

```sh
pwd
ls -la
echo "Hello world"
cd /tmp
echo "Hello" > message.txt
cat < message.txt
echo "Another line" >> message.txt
ls -la | grep txt
false && echo "This will not run"
false || echo "This will run"
sleep 5 &
export USER_LABEL=Student
echo $USER_LABEL
echo $?
```

## Project files

```text
mini_shell_c/
├── mini_shell.c
├── Makefile
└── README.md
```

## Clean build files

To remove the compiled executable:

```bash
make clean
```


